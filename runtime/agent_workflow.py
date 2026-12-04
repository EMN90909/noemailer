# SPDX-License-Identifier: MIT OR Apache-2.0
"""Approval-gated agent workflow on the reference SQLite delivery queue."""
import argparse
import hashlib
import json
import os
import re
import sqlite3
import time
from contextlib import closing
from pathlib import Path
if __package__:
    from .delivery_queue import DeliveryQueue, QueueFull
else:
    from delivery_queue import DeliveryQueue, QueueFull
if __package__:
    from .smtp_transport import compose, mailbox
else:
    from smtp_transport import compose, mailbox

ID = re.compile(r"^[A-Za-z0-9_-]{16,80}$")
MAX_DRAFTS = 5000
STATES = ("pending", "sending", "sent", "dead", "uncertain")
SCHEMA = """CREATE TABLE IF NOT EXISTS agent_drafts(
 id TEXT PRIMARY KEY, digest TEXT NOT NULL, payload TEXT NOT NULL,
 state TEXT NOT NULL CHECK(state IN ('draft','approved','submitted','rejected')),
 created REAL NOT NULL, updated REAL NOT NULL, queue_id TEXT
)"""

class AgentError(ValueError):
    def __init__(self, code):
        self.code = code
        super().__init__(code)

def require_id(value):
    if not isinstance(value, str) or not ID.fullmatch(value):
        raise AgentError("invalid_id")
    return value

def canonical(args):
    keys = {"sender", "to", "subject", "text"}
    if not isinstance(args, dict) or set(args) != keys:
        raise AgentError("invalid_arguments")
    if (not isinstance(args["to"], list) or not 1 <= len(args["to"]) <= 10
            or not all(isinstance(x, str) for x in args["to"])
            or not all(isinstance(args[x], str) for x in keys - {"to"})):
        raise AgentError("invalid_arguments")
    if len(args["subject"]) > 300 or len(args["text"].encode()) > 64000:
        raise AgentError("message_too_large")
    try:
        data = {"sender":mailbox(args["sender"]),
                "to":list(dict.fromkeys(mailbox(x) for x in args["to"])),
                "subject":args["subject"],"text":args["text"]}
        compose(**data)
    except (ValueError, TypeError, UnicodeError):
        raise AgentError("invalid_message") from None
    return json.dumps(data, sort_keys=True, ensure_ascii=True, separators=(",",":"))

def allowed(name):
    # Exact mailbox allowlists supplied by the operator, not tool arguments.
    return {mailbox(x.strip()) for x in os.getenv(name,"").split(",") if x.strip()}

def authorize(payload):
    data = json.loads(payload)
    if data["sender"] not in allowed("NOEMAILER_AGENT_SENDERS"):
        raise AgentError("sender_denied")
    if not set(data["to"]) <= allowed("NOEMAILER_AGENT_RECIPIENTS"):
        raise AgentError("recipient_denied")

class AgentStore:
    def __init__(self, path):
        # Never silently use the incompatible native queue schema or create a
        # new queue from the MCP process. Operator initializes the reference queue.
        p = Path(path).resolve(strict=True)
        if not p.is_file():
            raise AgentError("queue_unavailable")
        with closing(sqlite3.connect(p.as_uri()+"?mode=ro",uri=True,timeout=2)) as db:
            tables = {r[0] for r in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            if not {"messages","jobs"} <= tables or "native_mail_jobs" in tables:
                raise AgentError("unsupported_queue")
        self.queue = DeliveryQueue(p)
        with self.queue.transaction() as db:
            db.execute(SCHEMA)

    def get(self, db, key):
        row = db.execute("SELECT digest,payload,state,queue_id FROM agent_drafts WHERE id=?",
                         (require_id(key),)).fetchone()
        if row is None:
            raise AgentError("not_found")
        return row

    def describe(self, db, key, row):
        digest, payload, state, queue_id = row
        result = {"draft_id":key,"digest":digest,"state":state,"queue_id":queue_id}
        if queue_id:
            counts = dict(db.execute("SELECT state,count(*) FROM jobs WHERE message=? GROUP BY state",(queue_id,)))
            expected = len(json.loads(payload)["to"])
            result["delivery"] = {s:counts.get(s,0) for s in STATES}
            result["delivery_record_complete"] = sum(counts.values()) == expected
            result["smtp_acceptance_is_not_inbox_delivery"] = True
        return result

    def draft(self, key, args):
        require_id(key)
        payload = canonical(args)
        authorize(payload)
        digest = hashlib.sha256(payload.encode()).hexdigest()
        with self.queue.transaction() as db:
            old = db.execute("SELECT digest,payload,state,queue_id FROM agent_drafts WHERE id=?",(key,)).fetchone()
            if old:
                if old[0] != digest:
                    raise AgentError("idempotency_conflict")
                return self.describe(db,key,old)
            if db.execute("SELECT count(*) FROM agent_drafts").fetchone()[0] >= MAX_DRAFTS:
                raise AgentError("draft_capacity")
            now = time.time()
            db.execute("INSERT INTO agent_drafts VALUES(?,?,?,'draft',?,?,NULL)",(key,digest,payload,now,now))
            return self.describe(db,key,(digest,payload,"draft",None))

    def status(self,key):
        with self.queue.connection() as db:
            return self.describe(db,key,self.get(db,key))

    def review(self,key):
        # Operator CLI only: content is untrusted even when approved.
        with self.queue.connection() as db:
            row = self.get(db,key)
            return {**self.describe(db,key,row),"message":json.loads(row[1])}

    def decide(self,key,digest,approve):
        # Not exposed as an MCP tool. Approval binds to immutable content.
        with self.queue.transaction() as db:
            row = self.get(db,key)
            if row[0] != digest:
                raise AgentError("digest_mismatch")
            if row[2] not in (("draft",) if approve else ("draft","approved")):
                raise AgentError("invalid_state")
            if approve:
                authorize(row[1])
            db.execute("UPDATE agent_drafts SET state=?,updated=? WHERE id=?",
                       ("approved" if approve else "rejected",time.time(),key))
            return self.describe(db,key,self.get(db,key))

    def submit(self,key):
        with self.queue.transaction() as db:
            digest,payload,state,queue_id = self.get(db,key)
            if state == "submitted":
                return self.describe(db,key,(digest,payload,state,queue_id))
            if state != "approved":
                raise AgentError("approval_required")
            authorize(payload)  # revocations take effect before submission
            message = compose(**json.loads(payload))
            settings = [os.getenv("NOEMAILER_DKIM_"+x) for x in ("KEY_FILE","DOMAIN","SELECTOR")]
            if any(settings):
                if not all(settings):
                    raise AgentError("signing_configuration")
                if __package__:
                    from .dkim_signer import sign_file
                else:
                    from dkim_signer import sign_file
                message = sign_file(message,settings[1],settings[2],settings[0])
            try:
                queue_id = self.queue.enqueue_in_transaction(db,message)
            except QueueFull:
                raise AgentError("queue_full") from None
            db.execute("UPDATE agent_drafts SET state='submitted',queue_id=?,updated=? WHERE id=?",
                       (queue_id,time.time(),key))
            return self.describe(db,key,self.get(db,key))

def tools():
    string = {"type":"string"}
    key = {"type":"string","minLength":16,"maxLength":80,"pattern":"^[A-Za-z0-9_-]+$"}
    def tool(name, description, props, required, read):
        return {"name":name,"description":description,
                "inputSchema":{"type":"object","properties":props,"required":required,"additionalProperties":False},
                "outputSchema":{"type":"object"},
                "annotations":{"readOnlyHint":read,"destructiveHint":False,"idempotentHint":True,
                               "openWorldHint":not read}}
    return [
        tool("agent_draft","Persist a plain-text email draft. Reuse the same draft_id on retry; never sends. Operator approval is required.",
             {"draft_id":key,"sender":string,"to":{"type":"array","items":string,"minItems":1,"maxItems":10},
              "subject":{"type":"string","maxLength":300},"text":{"type":"string","maxLength":64000}},
             ["draft_id","sender","to","subject","text"],False),
        tool("agent_status","Inspect draft and per-recipient SMTP queue counts. Uncertain or purged records must never trigger automatic resend.",
             {"draft_id":key},["draft_id"],True),
        tool("agent_submit","Enqueue only an already operator-approved immutable draft, once. Not proof of delivery.",
             {"draft_id":key},["draft_id"],False)]

def call(name,args):
    if not isinstance(args,dict):
        raise AgentError("invalid_arguments")
    path = os.getenv("NOEMAILER_AGENT_QUEUE_PATH")
    if not path:
        raise AgentError("agent_workflow_disabled")
    if name == "agent_draft":
        if set(args) != {"draft_id","sender","to","subject","text"}:
            raise AgentError("invalid_arguments")
    elif name in ("agent_status","agent_submit"):
        if set(args) != {"draft_id"}:
            raise AgentError("invalid_arguments")
    else:
        raise AgentError("unknown_tool")
    store = AgentStore(path)
    if name == "agent_draft":
        return store.draft(args["draft_id"],{k:v for k,v in args.items() if k!="draft_id"})
    return (store.status if name=="agent_status" else store.submit)(args["draft_id"])

def main():
    parser = argparse.ArgumentParser(description="Trusted local operator only; never give agents shell access.")
    parser.add_argument("action",choices=("review","approve","reject"))
    parser.add_argument("draft_id")
    parser.add_argument("--digest")
    args = parser.parse_args()
    store = AgentStore(os.environ["NOEMAILER_AGENT_QUEUE_PATH"])
    if args.action == "review":
        result = store.review(args.draft_id)
    else:
        if not args.digest:
            parser.error("--digest from review is required")
        result = store.decide(args.draft_id,args.digest,args.action=="approve")
    print(json.dumps(result,ensure_ascii=True))

if __name__ == "__main__":
    main()
