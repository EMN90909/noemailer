# SPDX-License-Identifier: MIT OR Apache-2.0
"""Optional STARTTLS MX/submission listener. No relay; explicit local recipients."""
import asyncio
import os
import ssl
import time
import hmac
import sqlite3
from collections import OrderedDict
from aiosmtpd.smtp import SMTP, AuthResult, LoginPassword
if __package__:
    from .smtp_transport import mailbox
else:
    from smtp_transport import mailbox
if __package__:
    from .inbound_smtp import Inbox
else:
    from inbound_smtp import Inbox

class RateLimiter:
    def __init__(self,limit=30,window=60,capacity=10000):
        self.limit,self.window,self.capacity=limit,window,capacity
        self.entries=OrderedDict()
    def allow(self,key):
        now=time.monotonic()
        while self.entries and next(iter(self.entries.values()))[0]+self.window<=now:
            self.entries.popitem(last=False)
        if key not in self.entries:
            if len(self.entries)>=self.capacity:
                return False
            self.entries[key]=(now,1)
            return True
        start,n=self.entries[key]
        if n>=self.limit:
            return False
        self.entries[key]=(start,n+1)
        return True

class Receiver:
    def __init__(self,inbox,allowed,check_auth=False):
        self.inbox=inbox
        self.allowed=frozenset(mailbox(x) for x in allowed)
        if not self.allowed:
            raise ValueError("local recipient allowlist required")
        self.rate=RateLimiter()
        self.slots=asyncio.Semaphore(8)
        self.check_auth=check_auth

    async def handle_RCPT(self,server,session,envelope,address,options):
        try:
            address=mailbox(address)
        except ValueError:
            return "553 Invalid recipient"
        if address not in self.allowed:
            return "550 Relay denied"
        if options or len(envelope.rcpt_tos)>=50:
            return "452 Recipient limit or unsupported options"
        if address not in envelope.rcpt_tos:
            envelope.rcpt_tos.append(address)
        return "250 OK"

    async def handle_DATA(self,server,session,envelope):
        if not self.rate.allow(session.peer[0]):
            return "451 Rate limit"
        raw=envelope.original_content
        # Conservative abuse rules; never execute email body or attachments.
        if raw.count(b"\r\n")>100000 or b"\x00" in raw:
            return "554 Invalid message"
        try:
            async with self.slots:
                if self.check_auth:
                    if __package__:
                        from .mail_auth import evaluate
                    else:
                        from mail_auth import evaluate
                    try:
                        verdict=await asyncio.to_thread(evaluate,raw,session.peer[0],envelope.mail_from,session.host_name)
                    except Exception:
                        verdict={"dmarc":"indeterminate"}
                    if verdict.get("dmarc")=="fail" and verdict.get("policy")=="reject":
                        return "550 DMARC strict alignment failed"
                key=await asyncio.to_thread(self.inbox.store,envelope.mail_from,tuple(envelope.rcpt_tos),raw)
        except (sqlite3.Error,OSError,OverflowError):
            return "452 Storage unavailable"
        return "250 Stored "+key

async def serve(inbox,allowed,host,port,cert,key,*,submission=False,max_connections=128,check_auth=False):
    if not 1<=max_connections<=256:
        raise ValueError("invalid connection limit")
    context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version=ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(cert,key)
    user=os.getenv("NOEMAILER_INBOUND_USER","").encode()
    password=os.getenv("NOEMAILER_INBOUND_PASSWORD","").encode()
    if submission and (not user or len(password)<16):
        raise ValueError("submission requires configured user and strong password")
    def authenticate(server,session,envelope,mechanism,data):
        ok=isinstance(data,LoginPassword) and bool(user and password) and hmac.compare_digest(data.login,user) and hmac.compare_digest(data.password,password)
        return AuthResult(success=ok,handled=False)
    receiver=Receiver(inbox,allowed,check_auth)
    active=set()
    connection_rate=RateLimiter(limit=30)
    class LimitedSMTP(SMTP):
        def connection_made(self,transport):
            if self not in active:
                peer=transport.get_extra_info("peername")
                if len(active)>=max_connections or not peer or not connection_rate.allow(peer[0]):
                    transport.close()
                    return
                active.add(self)
            super().connection_made(transport)
        def connection_lost(self,exc):
            if self in active:
                active.discard(self)
                super().connection_lost(exc)
    loop=asyncio.get_running_loop()
    listener=await loop.create_server(lambda:LimitedSMTP(receiver,tls_context=context,
        require_starttls=submission,auth_required=submission,auth_require_tls=True,
        authenticator=authenticate if submission else None,
        auth_exclude_mechanism=[] if submission else ["LOGIN","PLAIN"],
        enable_SMTPUTF8=False,decode_data=False,data_size_limit=2*1024*1024,
        timeout=60,command_call_limit=100),host,port,backlog=max_connections)
    try:
        async with listener:
            await listener.serve_forever()
    finally:
        for protocol in tuple(active):
            if protocol.transport:
                protocol.transport.close()

if __name__=="__main__":
    import argparse
    p=argparse.ArgumentParser()
    p.add_argument("--db",required=True)
    p.add_argument("--recipient",action="append",required=True)
    p.add_argument("--host",default="127.0.0.1")
    p.add_argument("--port",type=int,default=2525)
    p.add_argument("--cert",required=True)
    p.add_argument("--key",required=True)
    p.add_argument("--submission",action="store_true")
    p.add_argument("--check-auth",action="store_true")
    args=p.parse_args()
    asyncio.run(serve(Inbox(args.db),args.recipient,args.host,args.port,args.cert,args.key,
        submission=args.submission,check_auth=args.check_auth))
