#!/usr/bin/env python3
# SPDX-License-Identifier: MIT OR Apache-2.0
import os, socket, subprocess, tempfile, time, ssl, smtplib, sqlite3, concurrent.futures, pathlib, sys
binary=str(pathlib.Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory() as tmp:
    cert=tmp+'/cert.pem';key=tmp+'/key.pem';db=tmp+'/inbox.sqlite'
    subprocess.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-days','1','-subj','/CN=localhost','-addext','subjectAltName=DNS:localhost,IP:127.0.0.1','-keyout',key,'-out',cert],check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    with socket.socket() as s:s.bind(('127.0.0.1',0));port=s.getsockname()[1]
    env=dict(os.environ,NOEMAILER_INBOUND_USER='fixture',NOEMAILER_INBOUND_PASSWORD='fixture-long-password')
    p=subprocess.Popen([binary,db,str(port),cert,key],env=env)
    ctx=ssl.create_default_context(cafile=cert)
    try:
        for _ in range(100):
            try:
                with socket.create_connection(('127.0.0.1',port),timeout=.2):break
            except OSError:time.sleep(.05)
        else:raise AssertionError('not listening')
        # CRLF split across reads, multiple commands in a single read, and
        # plaintext after STARTTLS must never be accepted as a TLS command.
        with socket.create_connection(('127.0.0.1',port),timeout=5) as sock:
            with sock.makefile('rb') as stream:
                assert stream.readline().startswith(b'220')
                sock.sendall(b'EHLO localhost\r')
                sock.sendall(b'\nNOOP\r\n')
                assert stream.readline().startswith(b'250-')
                assert stream.readline().startswith(b'250-')
                assert stream.readline().startswith(b'250 ')
                assert stream.readline().startswith(b'250 ')
                sock.sendall(b'STARTTLS\r\nNOOP\r\n')
                result=stream.readline()
                assert result.startswith((b'554',b'220')),result
                if result.startswith(b'220'):
                    # If the read ended exactly at STARTTLS, OpenSSL must
                    # reject the following plaintext rather than process it.
                    assert stream.readline()==b''
                else:
                    assert stream.readline()==b''
        with smtplib.SMTP('127.0.0.1',port,timeout=5) as c:
            c.ehlo();assert c.has_extn('starttls') and not c.has_extn('auth');assert c.mail('sender@example.test')[0]==530
            c.starttls(context=ctx);c.ehlo();assert c.has_extn('auth');assert c.docmd('AUTH','PLAIN AAAA')[0]==535
            c.login('fixture','fixture-long-password');assert c.mail('sender@example.test')[0]==250;assert c.rcpt('outside@example.test')[0]==550;c.rset()
            raw=b'From: sender@example.test\r\nTo: inbox@example.test\r\nSubject: Test\r\n\r\n.leading dot\r\n'
            assert c.sendmail('sender@example.test',['inbox@example.test'],raw)=={}
        def send(i):
            msg=raw+str(i).encode()+b'\r\n'
            with smtplib.SMTP('127.0.0.1',port,timeout=5) as c:
                c.ehlo();c.starttls(context=ctx);c.ehlo();c.login('fixture','fixture-long-password');assert c.sendmail('sender@example.test',['inbox@example.test'],msg)=={}
            return msg
        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as e:msgs=list(e.map(send,range(8)))
        with sqlite3.connect(db) as q:rows=q.execute('SELECT mime FROM native_inbox').fetchall()
        assert sorted(x[0] for x in rows)==sorted([raw,*msgs]);print('Native inbound fixture PASS: verified STARTTLS, AUTH gate, wrong-password rejection, relay denial, 8 concurrent clients, 9 durable byte-exact messages')
        with smtplib.SMTP('127.0.0.1',port,timeout=5) as c:
            c.ehlo();c.starttls(context=ctx);c.ehlo();c.login('fixture','fixture-long-password')
            for i in range(11):assert c.sendmail('sender@example.test',['inbox@example.test'],raw)=={}
            try:c.sendmail('sender@example.test',['inbox@example.test'],raw)
            except smtplib.SMTPDataError as e:assert e.smtp_code==451
            else:raise AssertionError('rate limit not enforced')
        with sqlite3.connect(db) as q:assert q.execute('SELECT count(*) FROM native_inbox').fetchone()[0]==20
        print('Native per-IP message rate limit PASS: 20 accepted, 21st rejected')
    finally:
        p.terminate();p.wait(timeout=35);assert p.returncode==0
