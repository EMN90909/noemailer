# SPDX-License-Identifier: MIT OR Apache-2.0
"""Operator CLI for inbound service, outbound workers and local queue inspection."""
import argparse
import asyncio
import json
import os
import signal
import ssl
import threading
if __package__:
    from .queue_backend import open_queue
else:
    from queue_backend import open_queue
if __package__:
    from .inbound_smtp import Inbox, SMTPServer
else:
    from inbound_smtp import Inbox, SMTPServer
if __package__:
    from .smtp_transport import SMTPConfig, SMTPPool, compose
else:
    from smtp_transport import SMTPConfig, SMTPPool, compose
if __package__:
    from .dkim_signer import sign_file
else:
    from dkim_signer import sign_file

def main():
    parser=argparse.ArgumentParser(prog="noemailer-service")
    sub=parser.add_subparsers(dest="command",required=True)
    inbound=sub.add_parser("inbound")
    inbound.add_argument("--db",required=True)
    inbound.add_argument("--recipient",action="append",required=True)
    inbound.add_argument("--host",default="127.0.0.1")
    inbound.add_argument("--port",type=int,default=2525)
    inbound.add_argument("--connections",type=int,default=128)
    inbound.add_argument("--max-message",type=int,default=2*1024*1024)
    inbound.add_argument("--cert")
    inbound.add_argument("--key")
    worker=sub.add_parser("worker")
    worker.add_argument("--db",required=True)
    worker.add_argument("--host",required=True)
    worker.add_argument("--port",type=int,default=587)
    worker.add_argument("--mode",choices=["starttls","implicit"],default="starttls")
    worker.add_argument("--workers",type=int,default=8)
    status=sub.add_parser("status")
    status.add_argument("--db",required=True)
    enqueue=sub.add_parser("enqueue")
    enqueue.add_argument("--db",required=True)
    enqueue.add_argument("--sender",required=True)
    enqueue.add_argument("--to",action="append",required=True)
    enqueue.add_argument("--subject",default="")
    enqueue.add_argument("--text",default="")
    for p in (worker,status,enqueue):
        p.add_argument('--backend',choices=['sqlite','postgresql','noesql'],default='sqlite')
    args=parser.parse_args()
    if args.command=="inbound":
        if bool(args.cert)!=bool(args.key):
            parser.error("certificate and key must be provided together")
        ctx=None
        if args.cert:
            ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            ctx.minimum_version=ssl.TLSVersion.TLSv1_2
            ctx.load_cert_chain(args.cert,args.key)
        async def serve():
            smtp=SMTPServer(Inbox(args.db),args.recipient,host=args.host,port=args.port,
                            max_connections=args.connections,max_message=args.max_message,tls_context=ctx)
            server=await smtp.start()
            try:
                async with server:
                    await server.serve_forever()
            finally:
                await smtp.close()
        try:
            asyncio.run(serve())
        except KeyboardInterrupt:
            pass
        return
    queue=open_queue(args.backend,os.environ['NOEMAILER_PG_DSN'] if args.backend=='postgresql' else args.db)
    if args.command=="status":
        print(json.dumps(queue.status()))
    elif args.command=="enqueue":
        msg=compose(args.sender,args.to,subject=args.subject,text=args.text)
        key=os.getenv("NOEMAILER_DKIM_KEY_FILE")
        domain=os.getenv("NOEMAILER_DKIM_DOMAIN")
        selector=os.getenv("NOEMAILER_DKIM_SELECTOR")
        if any((key,domain,selector)):
            if not all((key,domain,selector)):
                parser.error("all DKIM settings required")
            msg=sign_file(msg,domain,selector,key)
        print(queue.enqueue(msg))
    elif args.command=="worker":
        config=SMTPConfig(args.host,port=args.port,mode=args.mode,
            username=os.getenv("SMTP_USER",""),password=os.getenv("SMTP_PASSWORD",""),
            access_token=os.getenv("SMTP_ACCESS_TOKEN",""))
        stop=threading.Event()
        def halt(*_):
            stop.set()
        signal.signal(signal.SIGINT,halt)
        signal.signal(signal.SIGTERM,halt)
        with SMTPPool(config,max_connections=args.workers) as transport:
            queue.run(transport,stop,workers=args.workers)

if __name__=="__main__":
    main()
