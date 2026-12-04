# SPDX-License-Identifier: MIT OR Apache-2.0
"""Bounded async local-recipient SMTP sink, not an open relay."""
import asyncio
import re
import ssl
import sqlite3
import os
import time
import uuid
if __package__:
    from .smtp_transport import mailbox
else:
    from smtp_transport import mailbox

class Inbox:
    def __init__(self, path, max_bytes=512*1024*1024, max_messages=10000):
        self.path, self.max_bytes, self.max_messages = os.fspath(path), max_bytes, max_messages
        if self.path==":memory:" or max_bytes<=0 or max_messages<=0:
            raise ValueError("invalid inbox configuration")
        fd=os.open(self.path,os.O_CREAT|os.O_RDWR,0o600)
        os.close(fd)
        with self.db() as db:
            db.execute("PRAGMA journal_mode=WAL")
            db.execute("""CREATE TABLE IF NOT EXISTS inbox
              (id TEXT PRIMARY KEY, sender TEXT, recipients TEXT, received REAL, data BLOB)""")
    def db(self):
        from contextlib import contextmanager
        @contextmanager
        def connection():
            db=sqlite3.connect(self.path,timeout=5)
            try:
                db.execute("PRAGMA synchronous=FULL")
                with db:
                    yield db
            finally:
                db.close()
        return connection()
    def store(self,sender,targets,data):
        import json
        with self.db() as db:
            db.execute("BEGIN IMMEDIATE")
            n,size=db.execute("SELECT count(*),coalesce(sum(length(data)),0) FROM inbox").fetchone()
            if n>=self.max_messages or size+len(data)>self.max_bytes:
                raise OverflowError("inbox full")
            key=uuid.uuid4().hex
            db.execute("INSERT INTO inbox VALUES(?,?,?,?,?)",(key,sender,json.dumps(targets),time.time(),data))
        return key

class SMTPServer:
    def __init__(self,inbox,local_recipients,*,host="127.0.0.1",port=2525,
                 tls_context=None, max_connections=128, max_message=2*1024*1024,
                 max_recipients=50, timeout=30):
        self.inbox=inbox
        self.local=frozenset(mailbox(x) for x in local_recipients)
        if not self.local or not 1<=max_connections<=1024 or not 1024<=max_message<=25*1024*1024 or not 1<=max_recipients<=100 or not 1<=timeout<=300:
            raise ValueError("invalid SMTP limits")
        if host not in ("127.0.0.1","::1","localhost") and tls_context is None:
            raise ValueError("non-loopback listener requires implicit TLS")
        if max_connections*max_message>512*1024*1024:
            raise ValueError("connection/message memory budget exceeds 512 MiB")
        self.host,self.port,self.tls=host,port,tls_context
        self.max_connections,self.max_message,self.max_recipients,self.timeout=max_connections,max_message,max_recipients,timeout
        self.active=0
        self.server=None
        self.tasks=set()
        self.closing=False

    async def start(self):
        if self.server is not None:
            raise RuntimeError("already started")
        self.closing=False
        options={"ssl":self.tls,"limit":1024,"backlog":min(self.max_connections,256)}
        if self.tls is not None:
            options["ssl_handshake_timeout"]=self.timeout
        self.server=await asyncio.start_server(self.handle,self.host,self.port,**options)
        return self.server

    async def close(self):
        self.closing=True
        if self.server:
            self.server.close()
            await self.server.wait_closed()
            self.server=None
        if self.tasks:
            _,pending=await asyncio.wait(tuple(self.tasks),timeout=self.timeout)
            for task in pending:
                task.cancel()
            await asyncio.gather(*pending,return_exceptions=True)

    async def handle(self,reader,writer):
        async def reply(data):
            writer.write(data+b"\r\n")
            await asyncio.wait_for(writer.drain(),self.timeout)
        async def read():
            line=await asyncio.wait_for(reader.readline(),self.timeout)
            if not line:
                raise EOFError
            if not line.endswith(b"\r\n"):
                raise ValueError("invalid line framing")
            return line
        if self.active>=self.max_connections or self.closing:
            try:
                await reply(b"421 busy")
            finally:
                writer.close()
            return
        self.active+=1
        task=asyncio.current_task()
        self.tasks.add(task)
        try:
            await reply(b"220 noemailer ESMTP")
            greeted=False
            sender=None
            targets=[]
            for _ in range(1000):
                line=await read()
                if len(line)>512 or not line.isascii() or b"\x00" in line:
                    await reply(b"500 invalid command")
                    break
                verb,_,arg=line[:-2].partition(b" ")
                verb=verb.upper()
                if verb==b"QUIT":
                    await reply(b"221 bye")
                    break
                if verb in (b"EHLO",b"HELO") and arg:
                    greeted=True
                    sender,targets=None,[]
                    if verb==b"EHLO":
                        await reply(b"250-noemailer\r\n250 SIZE "+str(self.max_message).encode())
                    else:
                        await reply(b"250 noemailer")
                elif verb==b"NOOP":
                    await reply(b"250 OK")
                elif verb==b"RSET":
                    sender,targets=None,[]
                    await reply(b"250 reset")
                elif not greeted:
                    await reply(b"503 send HELO first")
                elif verb==b"MAIL":
                    sender,targets=None,[]
                    match=re.fullmatch(rb"FROM:<([^<>]*)>(?: SIZE=([0-9]+))?",arg,re.I)
                    if not match:
                        await reply(b"501 invalid sender")
                        continue
                    if match[2] and int(match[2])>self.max_message:
                        await reply(b"552 message too large")
                        continue
                    try:
                        sender=mailbox(match[1].decode()) if match[1] else ""
                    except ValueError:
                        await reply(b"501 invalid sender")
                        continue
                    await reply(b"250 sender OK")
                elif verb==b"RCPT":
                    if sender is None:
                        await reply(b"503 send MAIL first")
                        continue
                    match=re.fullmatch(rb"TO:<([^<>]+)>",arg,re.I)
                    try:
                        target=mailbox(match[1].decode()) if match else None
                    except ValueError:
                        target=None
                    if target not in self.local:
                        await reply(b"550 recipient unavailable")
                    elif len(targets)>=self.max_recipients:
                        await reply(b"452 too many recipients")
                    else:
                        if target not in targets:
                            targets.append(target)
                        await reply(b"250 recipient OK")
                elif verb==b"DATA" and not arg:
                    if sender is None or not targets:
                        await reply(b"503 envelope incomplete")
                        continue
                    await reply(b"354 end with dot")
                    data=bytearray()
                    # Absolute deadline prevents indefinitely slow DATA streams.
                    deadline=asyncio.get_running_loop().time()+self.timeout
                    while True:
                        remaining=deadline-asyncio.get_running_loop().time()
                        if remaining<=0:
                            raise TimeoutError
                        row=await asyncio.wait_for(read(),remaining)
                        if row==b".\r\n":
                            break
                        if len(row)>1001 or not row.isascii() or b"\x00" in row:
                            await reply(b"554 invalid message line")
                            return
                        if row.startswith(b"."):
                            row=row[1:]
                        if len(data)+len(row)>self.max_message:
                            await reply(b"552 message too large")
                            return
                        data.extend(row)
                    try:
                        key=await asyncio.to_thread(self.inbox.store,sender,tuple(targets),bytes(data))
                    except (sqlite3.Error,OverflowError,OSError):
                        await reply(b"452 storage unavailable")
                    else:
                        await reply(b"250 stored "+key.encode())
                    sender,targets=None,[]
                else:
                    await reply(b"502 command unsupported")
        except (EOFError,TimeoutError,ValueError,OSError,ssl.SSLError):
            pass
        finally:
            self.active-=1
            self.tasks.discard(task)
            writer.close()
            try:
                await asyncio.wait_for(writer.wait_closed(),self.timeout)
            except (OSError,TimeoutError):
                pass
