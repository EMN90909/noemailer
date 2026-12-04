# SPDX-License-Identifier: MIT OR Apache-2.0
"""Durable local queue. Per-recipient jobs; interrupted sends require reconciliation."""
import concurrent.futures
from contextlib import contextmanager
import os
import sqlite3
import time
import uuid
import smtplib
if __package__:
    from .smtp_transport import Message, mailbox, recipients, MAX_MESSAGE, DeliveryError
else:
    from smtp_transport import Message, mailbox, recipients, MAX_MESSAGE, DeliveryError

SCHEMA = """
CREATE TABLE IF NOT EXISTS messages (
 id TEXT PRIMARY KEY, sender TEXT NOT NULL, message_id TEXT NOT NULL, data BLOB NOT NULL,
 created REAL NOT NULL
);
CREATE TABLE IF NOT EXISTS jobs (
 id TEXT PRIMARY KEY, message TEXT NOT NULL REFERENCES messages(id) ON DELETE CASCADE,
 recipient TEXT NOT NULL, state TEXT NOT NULL CHECK(state IN
 ('pending','sending','sent','dead','uncertain')), attempts INTEGER NOT NULL DEFAULT 0,
 due REAL NOT NULL, updated REAL NOT NULL, token TEXT, code INTEGER,
 UNIQUE(message,recipient)
);
CREATE INDEX IF NOT EXISTS due_jobs ON jobs(state,due);
"""
class QueueFull(Exception):
    pass

class DeliveryQueue:
    def __init__(self, path, max_jobs=10000, max_bytes=512*1024*1024, max_attempts=8):
        if not 1 <= max_jobs <= 1000000 or max_bytes < MAX_MESSAGE or not 1 <= max_attempts <= 30:
            raise ValueError("invalid queue limits")
        self.path = os.fspath(path)
        if self.path == ":memory:":
            raise ValueError("durable filesystem path required")
        self.max_jobs, self.max_bytes, self.max_attempts = max_jobs, max_bytes, max_attempts
        # Precreate private DB; operator must also secure parent directory.
        fd = os.open(self.path, os.O_CREAT | os.O_RDWR, 0o600)
        os.close(fd)
        with self.connection() as db:
            db.execute("PRAGMA journal_mode=WAL")
            db.executescript(SCHEMA)

    @contextmanager
    def connection(self):
        db = sqlite3.connect(self.path, timeout=10, isolation_level=None)
        try:
            db.execute("PRAGMA foreign_keys=ON")
            db.execute("PRAGMA synchronous=FULL")
            db.execute("PRAGMA busy_timeout=10000")
            yield db
        finally:
            db.close()

    @contextmanager
    def transaction(self):
        with self.connection() as db:
            db.execute("BEGIN IMMEDIATE")
            try:
                yield db
                db.commit()
            except BaseException:
                db.rollback()
                raise

    def lock_quota(self,db):
        # SQLite BEGIN IMMEDIATE already serializes writers.
        pass

    def enqueue(self, message):
        with self.transaction() as db:
            return self.enqueue_in_transaction(db, message)

    def enqueue_in_transaction(self, db, message):
        """Internal: caller owns an active write transaction and its commit."""
        if not isinstance(message, Message) or not isinstance(message.data, bytes):
            raise TypeError("expected composed Message")
        import re
        if (not 0 < len(message.data) <= MAX_MESSAGE or not message.data.isascii()
                or b"\x00" in message.data or re.search(rb"(?<!\r)\n|\r(?!\n)", message.data)
                or any(len(line)>998 for line in message.data.split(b"\r\n"))):
            raise ValueError("invalid wire message")
        sender, targets = mailbox(message.sender), recipients(message.recipients)
        if not targets:
            raise ValueError("recipient required")
        key, now = uuid.uuid4().hex, time.time()
        self.lock_quota(db)
        n = db.execute("SELECT count(*) FROM jobs").fetchone()[0]
        size = db.execute("SELECT coalesce(sum(length(data)),0) FROM messages").fetchone()[0]
        if n + len(targets) > self.max_jobs or size + len(message.data) > self.max_bytes:
            raise QueueFull("queue capacity reached; purge completed jobs")
        db.execute("INSERT INTO messages VALUES(?,?,?,?,?)",
                   (key, sender, message.message_id, message.data, now))
        db.executemany("INSERT INTO jobs(id,message,recipient,state,due,updated) VALUES(?,?,?,'pending',?,?)",
                       [(uuid.uuid4().hex,key,r,now,now) for r in targets])
        return key

    def claim(self):
        now, token = time.time(), uuid.uuid4().hex
        with self.transaction() as db:
            row = db.execute("""SELECT id,message,recipient,attempts FROM jobs
                WHERE state='pending' AND due<=? ORDER BY due,id LIMIT 1""",(now,)).fetchone()
            if row is None:
                return None
            jid, mid, target, attempts = row
            db.execute("UPDATE jobs SET state='sending',attempts=attempts+1,token=?,updated=? WHERE id=?",
                       (token,now,jid))
            sender, msgid, raw = db.execute("SELECT sender,message_id,data FROM messages WHERE id=?",(mid,)).fetchone()
        return jid, token, attempts+1, Message(sender,(target,),msgid,raw)

    def finish(self, jid, token, attempts, state, code=None):
        if state not in ("sent","dead","uncertain","pending"):
            raise ValueError("invalid state")
        if state == "pending" and attempts >= self.max_attempts:
            state = "dead"
        now = time.time()
        delay = min(3600, 15 * 2**min(attempts-1,8)) if state == "pending" else 0
        with self.transaction() as db:
            changed = db.execute("""UPDATE jobs SET state=?,code=?,due=?,updated=?,token=NULL
                 WHERE id=? AND token=? AND state='sending' AND attempts=?""",
                 (state,code,now+delay,now,jid,token,attempts)).rowcount
            if changed != 1:
                raise RuntimeError("stale queue claim")

    def status(self):
        with self.connection() as db:
            counts = dict(db.execute("SELECT state,count(*) FROM jobs GROUP BY state"))
        return {state: counts.get(state,0) for state in ("pending","sending","sent","dead","uncertain")}

    def recover_stopped_workers(self):
        """Operator only: stop ALL workers first. Never automatically resend."""
        with self.transaction() as db:
            return db.execute("UPDATE jobs SET state='uncertain',token=NULL,updated=? WHERE state='sending'",
                              (time.time(),)).rowcount

    def resolve_uncertain(self, jid, *, delivered):
        if type(delivered) is not bool:
            raise ValueError("explicit reconciliation required")
        with self.transaction() as db:
            if db.execute("UPDATE jobs SET state=?,due=?,updated=? WHERE id=? AND state='uncertain'",
                          ("sent" if delivered else "dead",time.time(),time.time(),jid)).rowcount != 1:
                raise ValueError("unknown uncertain job")

    def purge_completed(self, before):
        with self.transaction() as db:
            n = db.execute("DELETE FROM jobs WHERE state IN ('sent','dead') AND updated<?",(before,)).rowcount
            db.execute("DELETE FROM messages WHERE NOT EXISTS (SELECT 1 FROM jobs WHERE jobs.message=messages.id)")
            return n

    def deliver_one(self, transport):
        claim = self.claim()
        if claim is None:
            return False
        jid, token, attempts, message = claim
        state, code = "uncertain", None
        try:
            result = transport.send(message)
            code = result.code
            state = "sent" if result.accepted else "uncertain"
        except DeliveryError as e:
            code = e.code
            if e.uncertain:
                state = "uncertain"
            elif e.rejected and len(e.rejected)==1 and e.code is None:
                code = e.rejected[0].code
                state = "pending" if 400<=code<500 else "dead"
            elif e.retryable:
                state = "pending"
            elif code is None:
                # Previous SMTP transport marks pre-DATA network loss as non-uncertain.
                state = "pending" if e.phase in ("MAIL FROM","RCPT TO") else "dead"
            else:
                state = "dead"
        except smtplib.SMTPResponseException as e:
            # Connect/auth failures occur before a message transaction starts.
            code = e.smtp_code
            state = "pending" if 400<=code<500 else "dead"
        except (OSError, smtplib.SMTPException):
            # Unknown origin, conservatively avoid resending.
            state = "uncertain"
        except Exception:
            state = "uncertain"
        self.finish(jid,token,attempts,state,code)
        return True

    def run(self, transport, stop, workers=8, idle=0.25):
        """Blocking service; stop is a threading.Event. Pool should match worker count."""
        if not 1 <= workers <= 64 or not 0.01 <= idle <= 10:
            raise ValueError("invalid worker limits")
        def loop():
            while not stop.is_set():
                try:
                    if not self.deliver_one(transport):
                        stop.wait(idle)
                except BaseException:
                    stop.set()
                    raise
        with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as executor:
            futures = [executor.submit(loop) for _ in range(workers)]
            for future in concurrent.futures.as_completed(futures):
                future.result()
