# SPDX-License-Identifier: MIT OR Apache-2.0
"""Local developer tools. No sending, credentials, arbitrary paths or network access."""
import os
import sqlite3
from pathlib import Path
if __package__:
    from .smtp_transport import compose, mailbox
else:
    from smtp_transport import compose, mailbox

def tool_list():
    def tool(name,description,properties,required):
        return {"name":name,"description":description,"inputSchema":{
            "type":"object","properties":properties,"required":required,"additionalProperties":False}}
    string={"type":"string"}
    array={"type":"array","items":string,"maxItems":100}
    return [
        tool("validate_mailbox","Validate and normalize a bare SMTP mailbox",{"address":string},["address"]),
        tool("preview_message","Build MIME locally without sending or signing",
            {"sender":string,"to":array,"cc":array,"bcc":array,"subject":string,"text":string,"html":string},["sender","to"]),
        tool("queue_status","Aggregate counts from the operator-configured delivery queue",{},[]),
        tool("mail_capabilities","Return implemented reference-runtime features and native limitations",{},[])
    ]

def call(name,args):
    if not isinstance(args,dict):
        raise ValueError("object expected")
    if name=="validate_mailbox":
        if set(args)!={"address"}:
            raise ValueError("invalid arguments")
        return {"address":mailbox(args["address"])}
    if name=="preview_message":
        allowed={"sender","to","cc","bcc","subject","text","html"}
        if not set(args)<=allowed or not {"sender","to"}<=set(args):
            raise ValueError("invalid arguments")
        for key in ("to","cc","bcc"):
            if key in args and not isinstance(args[key],list):
                raise ValueError("expected recipient array")
        m=compose(**args)
        if len(m.data)>256000:
            raise ValueError("preview too large")
        return {"message_id":m.message_id,"recipient_count":len(m.recipients),
                "size":len(m.data),"mime":m.data.decode("ascii")}
    if args:
        raise ValueError("unexpected arguments")
    if name=="queue_status":
        path=os.getenv("NOEMAILER_QUEUE_PATH")
        if not path:
            return {"configured":False}
        # Only a trusted environment variable controls the path; never create a DB.
        uri=Path(path).resolve(strict=True).as_uri()+"?mode=ro"
        db=sqlite3.connect(uri,uri=True,timeout=2)
        try:
            counts=dict(db.execute("SELECT state,count(*) FROM jobs GROUP BY state"))
        finally:
            db.close()
        return {"configured":True,"counts":{s:counts.get(s,0) for s in
                ("pending","sending","sent","dead","uncertain")}}
    if name=="mail_capabilities":
        return {"runtime":"reference","smtp_submission":True,"inbound_smtp":True,
                "dkim":"RSA-SHA256 with dkimpy installed","queue":"SQLite WAL",
                "native_networking":"not qualified","tools_can_send":False}
    raise ValueError("unknown tool")
