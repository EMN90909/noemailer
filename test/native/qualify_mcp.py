#!/usr/bin/env python3
# SPDX-License-Identifier: MIT OR Apache-2.0
"""Loopback-only native MCP qualification; never connects to a mail relay."""
import http.client
import json
import os
import pathlib
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time

VERSION="2025-11-25"
KEY="request_1234567890"
TOKEN="fixture-token-"+"x"*48
MSG={"draft_id":KEY,"sender":"agent@example.test","to":["recipient@example.test"],
     "subject":"Qualification","text":"First\n.second\n"}

def req(method,params=None,i=1):
    return {"jsonrpc":"2.0","id":i,"method":method,"params":params or {}}
INIT=req("initialize",{"protocolVersion":VERSION,"capabilities":{},"clientInfo":{"name":"fixture","version":"1"}})
READY={"jsonrpc":"2.0","method":"notifications/initialized"}
def tool(name,args):
    return req("tools/call",{"name":name,"arguments":args})
def data(response):
    result=response["result"]
    assert not result.get("isError"),result
    return result["structuredContent"]
def error(response,code):
    assert response["result"]["isError"],response
    assert response["result"]["structuredContent"]["code"]==code,response

def main():
    binary=str(pathlib.Path(sys.argv[1]).resolve())
    env={k:v for k,v in os.environ.items() if not k.startswith(("NOEMAILER_","SMTP_"))}
    env.update(NOEMAILER_QUEUE_BACKEND="sqlite",NOEMAILER_AGENT_SENDERS=MSG["sender"],
               NOEMAILER_AGENT_RECIPIENTS=MSG["to"][0],NOEMAILER_MCP_TOKEN=TOKEN)
    with tempfile.TemporaryDirectory() as tmp:
        db=str(pathlib.Path(tmp)/"native.sqlite")
        def run(args,**kw):
            return subprocess.run([binary,*args],env=env,capture_output=True,timeout=20,**kw)
        def stdio(*requests):
            raw="".join(json.dumps(r)+"\n" for r in (INIT,READY,*requests)).encode()
            p=run(["mcp-stdio",db],input=raw,check=True)
            responses=[json.loads(line) for line in p.stdout.splitlines()]
            assert responses[0]["result"]["protocolVersion"]==VERSION,responses
            assert len(responses)==len(requests)+1,responses
            return responses[1:]
        tools,first,replay,conflict,denied,invalid,policy=stdio(
            req("tools/list"),tool("agent_draft",MSG),tool("agent_draft",MSG),
            tool("agent_draft",{**MSG,"text":"changed"}),
            tool("agent_submit",{"draft_id":KEY}),
            tool("agent_draft",{**MSG,"subject":"inject\nBcc: a@example.test"}),
            tool("agent_draft",{**MSG,"to":["outside@example.test"]}))
        assert {t["name"] for t in tools["result"]["tools"]}=={
            "mail_capabilities","queue_status","agent_draft","agent_submit","agent_status"}
        assert data(first)==data(replay)
        error(conflict,"idempotency_conflict")
        error(denied,"approval_required")
        error(invalid,"invalid_arguments")
        error(policy,"mailbox_denied")
        review=json.loads(run(["mcp-operator",db,"review",KEY],check=True).stdout)
        assert review["text"]==MSG["text"]
        assert run(["mcp-operator",db,"approve",KEY,"wrong"]).returncode!=0
        run(["mcp-operator",db,"approve",KEY,review["digest"]],check=True)
        a,b,q=stdio(tool("agent_submit",{"draft_id":KEY}),tool("agent_submit",{"draft_id":KEY}),tool("queue_status",{}))
        assert data(a)==data(b) and data(q)["pending"]==1
        job=data(a)["queue_id"]
        with sqlite3.connect(db) as conn:
            rows=conn.execute("SELECT id,mime FROM native_mail_jobs").fetchall()
            assert len(rows)==1 and rows[0][0]==job
            assert rows[0][1].endswith(b"First\r\n.second\r\n")
            conn.execute("UPDATE native_mail_jobs SET state=4 WHERE id=?",(job,))
        assert data(stdio(tool("agent_status",{"draft_id":KEY}))[0])["delivery_state"]=="uncertain"
        with sqlite3.connect(db) as conn:
            conn.execute("DELETE FROM native_mail_jobs")
        r=data(stdio(tool("agent_submit",{"draft_id":KEY}))[0])
        assert r["queue_id"]==job and not r["delivery_record_complete"]
        ref=str(pathlib.Path(tmp)/"reference.sqlite")
        with sqlite3.connect(ref) as conn: conn.execute("CREATE TABLE jobs(id TEXT)")
        assert run(["mcp-stdio",ref],input=b"").returncode!=0
        with sqlite3.connect(ref) as conn:
            assert not conn.execute("SELECT name FROM sqlite_master WHERE name='native_mail_jobs'").fetchone()
        with socket.socket() as sock:
            sock.bind(("127.0.0.1",0));port=sock.getsockname()[1]
        p=subprocess.Popen([binary,"mcp-http",db,str(port)],env=env)
        def http(payload=None,token=TOKEN,method="POST",extra=None):
            conn=http.client.HTTPConnection("127.0.0.1",port,timeout=4)
            headers={"Authorization":"Bearer "+token,"Content-Type":"application/json",
                     "Accept":"application/json, text/event-stream",**(extra or {})}
            try:
                conn.request(method,"/mcp",json.dumps(payload) if payload is not None else None,headers)
                r=conn.getresponse();raw=r.read()
                return r.status,json.loads(raw) if raw else None
            finally: conn.close()
        try:
            until=time.monotonic()+8
            while True:
                try:
                    code,_=http(method="GET")
                    assert code==405
                    break
                except OSError:
                    assert p.poll() is None and time.monotonic()<until
                    time.sleep(.05)
            assert http(INIT,token="wrong")[0]==401
            assert http(INIT,extra={"Origin":"https://untrusted.example"})[0]==403
            assert http(INIT,extra={"Host":"untrusted.example"})[0]==403
            assert http(INIT)[1]["result"]["protocolVersion"]==VERSION
            assert http(READY)==(202,None)
            code,res=http(tool("agent_status",{"draft_id":KEY}),extra={"MCP-Protocol-Version":VERSION})
            assert code==200 and data(res)["queue_id"]==job
            assert http(req("tools/list"),extra={"MCP-Protocol-Version":"invalid"})[0]==400
            assert http(method="DELETE")[0]==405
        finally:
            p.terminate()
            p.wait(timeout=15)
        assert p.returncode==0,p.returncode
    print("Native MCP stdio, HTTP, approval, idempotency, queue state and isolation PASS")

if __name__=="__main__": main()
