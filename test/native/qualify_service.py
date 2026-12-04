#!/usr/bin/env python3
# SPDX-License-Identifier: MIT OR Apache-2.0
"""Loopback-only qualification harness; Python is NOT a mail-service runtime."""
import argparse
import os
import pathlib
import re
import smtplib
import socket
import sqlite3
import ssl
import subprocess
import tempfile
import time

RAW = b"From: sender@example.test\r\nTo: inbox@example.test\r\nSubject: native fixture\r\n\r\n.leading dot\r\nbody\r\n"
SENDER, RECIPIENT = "sender@example.test", "inbox@example.test"

def wait_for(predicate, timeout=20):
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        result = predicate()
        if result:
            return result
        time.sleep(.1)
    raise AssertionError("qualification deadline exceeded")

def reserve_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1",0))
        return s.getsockname()[1]

def finish(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=35)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            raise AssertionError("service shutdown exceeded deadline")
    assert proc.returncode == 0, f"service exited {proc.returncode}"

def run(binary, args, env, data=None):
    return subprocess.run([str(binary),*map(str,args)], input=data, env=env,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True, timeout=20).stdout

def counts(binary, location, env):
    return dict((k,int(v)) for k,v in (x.split() for x in run(binary,["status",location],env).decode().splitlines()))

def inbox_rows(path):
    try:
        with sqlite3.connect(path) as db:
            return db.execute("SELECT sender,recipient,mime FROM native_inbox ORDER BY id").fetchall()
    except sqlite3.Error:
        return []

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument("binary",type=pathlib.Path)
    ap.add_argument("--backend",choices=["sqlite","postgresql","noesql"],default="sqlite")
    args=ap.parse_args()
    binary=args.binary.resolve()
    # A dedicated disposable remote database is mandatory: the fixture will enqueue mail.
    if args.backend!="sqlite" and os.environ.get("NOEMAILER_TEST_DISPOSABLE_DB")!="YES":
        raise SystemExit("Set NOEMAILER_TEST_DISPOSABLE_DB=YES only for an empty dedicated test database")
    env={k:v for k,v in os.environ.items() if not k.startswith(("SMTP_","NOEMAILER_DKIM_","NOEMAILER_INBOUND_","NOEMAILER_CHECK_AUTH"))}
    env["NOEMAILER_QUEUE_BACKEND"]=args.backend
    with tempfile.TemporaryDirectory(prefix="noemailer-native-") as tmp:
        root=pathlib.Path(tmp)
        cert,key=root/"cert.pem",root/"key.pem"
        subprocess.run(["openssl","req","-x509","-newkey","rsa:2048","-nodes","-days","1","-subj","/CN=localhost","-addext","subjectAltName=DNS:localhost,IP:127.0.0.1","-keyout",str(key),"-out",str(cert)],check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=20)
        env["SSL_CERT_FILE"]=str(cert)
        inbox=root/"inbox.sqlite"
        location=root/"queue.sqlite"
        if args.backend=="noesql":
            location=root/"spool"
            location.mkdir(mode=0o700)
            env["NOEMAILER_NOESQL_EXPERIMENTAL"]="1"
        if args.backend!="sqlite":
            assert not any(counts(binary,location,env).values()), "disposable database must be empty"
        port=reserve_port()
        auth_env=dict(env,NOEMAILER_INBOUND_USER="fixture",NOEMAILER_INBOUND_PASSWORD="fixture-long-password")
        server=subprocess.Popen([str(binary),"inbound",str(inbox),RECIPIENT,"127.0.0.1",str(port),str(cert),str(key),"submission"],env=auth_env)
        try:
            def ready():
                assert server.poll() is None,"inbound service exited"
                try:
                    with socket.create_connection(("127.0.0.1",port),timeout=.5):
                        return True
                except OSError:
                    return False
            wait_for(ready)
            ctx=ssl.create_default_context(cafile=str(cert))
            with smtplib.SMTP("127.0.0.1",port,timeout=5) as smtp:
                smtp.ehlo()
                assert smtp.has_extn("starttls")
                assert not smtp.has_extn("auth")
                assert smtp.mail(SENDER)[0]==530
                smtp.starttls(context=ctx)
                smtp.ehlo()
                assert smtp.has_extn("auth")
                smtp.login("fixture","fixture-long-password")
                assert smtp.mail(SENDER)[0]==250
                assert smtp.rcpt("outside@example.test")[0]==550
                smtp.rset()
                assert not smtp.sendmail(SENDER,[RECIPIENT],RAW)
            rows=wait_for(lambda:inbox_rows(inbox))
            assert rows==[(SENDER,RECIPIENT,RAW)],rows
            signing=dict(env,NOEMAILER_DKIM_DOMAIN="example.test",NOEMAILER_DKIM_SELECTOR="fixture",NOEMAILER_DKIM_KEY_FILE=str(key))
            ident=run(binary,["enqueue",location,SENDER,RECIPIENT],signing,RAW).strip()
            assert re.fullmatch(rb"[a-f0-9]{32}",ident)
            assert counts(binary,location,env)["pending"]==1
            workers=dict(env,SMTP_USER="fixture",SMTP_PASSWORD="fixture-long-password")
            worker=subprocess.Popen([str(binary),"worker",str(location),"localhost",str(port),"starttls","4"],env=workers)
            try:
                wait_for(lambda:counts(binary,location,env)["sent"]==1)
                assert worker.poll() is None
            finally:
                finish(worker)
            rows=inbox_rows(inbox)
            assert len(rows)==2
            signed=rows[1][2]
            assert signed.startswith(b"DKIM-Signature:") and signed.endswith(RAW),signed
            if args.backend=="sqlite":
                with sqlite3.connect(location) as db:
                    stored=db.execute("SELECT mime FROM native_mail_jobs WHERE id=?",(ident.decode(),)).fetchone()[0]
                    assert stored==signed
                    # Simulate interrupted delivery only while all workers are stopped.
                    db.execute("UPDATE native_mail_jobs SET state=1,token='interrupted' WHERE id=?",(ident.decode(),))
                assert run(binary,["recover",location,"ALL-WORKERS-STOPPED"],env).strip()==b"1"
                assert counts(binary,location,env)["uncertain"]==1
            print(f"{args.backend}: inbound STARTTLS, AUTH, no relay, durable inbox, DKIM-preserving outbound and queue delivery PASS")
        finally:
            finish(server)

if __name__=="__main__":
    main()
