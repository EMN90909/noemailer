#!/usr/bin/env python3
# Development test only. No Python runtime dependency in the native mailer.
import os, pathlib, socket, sqlite3, ssl, subprocess, tempfile, time, unittest, smtplib
ROOT=pathlib.Path(__file__).resolve().parents[1]
BIN=pathlib.Path(os.environ.get("NOEMAILER_TEST_BIN",str(ROOT/"build/noemailer-smtp")))
class NativeSMTP(unittest.TestCase):
    def test_tls_modes_and_no_relay(self):
        with tempfile.TemporaryDirectory() as directory:
            d=pathlib.Path(directory)
            cert,key=d/"cert.pem",d/"key.pem"
            subprocess.run(["openssl","req","-x509","-newkey","rsa:2048","-nodes","-days","1",
                "-subj","/CN=localhost","-addext","subjectAltName=DNS:localhost",
                "-keyout",str(key),"-out",str(cert)],check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            message=b"From: a@example.test\r\nTo: b@example.test\r\nSubject: test\r\n\r\n.dot\r\n"
            path=d/"message.eml";path.write_bytes(message)
            for mode in ("starttls","implicit"):
                with socket.socket() as s:
                    s.bind(("127.0.0.1",0));port=s.getsockname()[1]
                db=d/(mode+".db")
                server=subprocess.Popen([str(BIN),"serve",str(port),"b@example.test",str(db),str(cert),str(key),mode],
                    stdout=subprocess.DEVNULL,stderr=subprocess.PIPE,text=True)
                try:
                    import select
                    ready,_,_=select.select([server.stderr],[],[],10)
                    self.assertTrue(ready)
                    self.assertIn("listening",server.stderr.readline())
                    env=dict(os.environ,SSL_CERT_FILE=str(cert))
                    env.pop("NOEMAILER_SMTP_USER",None);env.pop("NOEMAILER_SMTP_PASSWORD",None)
                    def send(to,host="localhost",e=env):
                        return subprocess.run([str(BIN),"send",host,str(port),mode,"a@example.test",to,str(path)],
                            env=e,capture_output=True,text=True,timeout=20)
                    good=send("b@example.test")
                    self.assertEqual(good.returncode,0,good.stdout+good.stderr)
                    bad=send("outside@example.test")
                    self.assertEqual(bad.returncode,1)
                    self.assertIn("550",bad.stdout)
                    wrong=send("b@example.test","127.0.0.1")
                    self.assertEqual(wrong.returncode,1)
                    self.assertIn("-4",wrong.stdout)
                    queue=d/(mode+"-queue.db")
                    def run_queue(*args):
                        return subprocess.run([str(BIN),*map(str,args)],env=env,capture_output=True,text=True,timeout=20)
                    queued=run_queue("enqueue",queue,"a@example.test","b@example.test",path)
                    self.assertEqual(queued.returncode,0,queued.stdout+queued.stderr)
                    delivered=run_queue("work",queue,"localhost",port,mode)
                    self.assertEqual(delivered.returncode,0,delivered.stdout+delivered.stderr)
                    empty=run_queue("work",queue,"localhost",port,mode)
                    self.assertIn("queue empty",empty.stdout)
                    with sqlite3.connect(queue) as con:
                        self.assertEqual(con.execute("SELECT state,attempts FROM native_mail_jobs").fetchall(),[(2,1)])
                    with sqlite3.connect(db) as con:
                        self.assertEqual(con.execute("SELECT mime FROM native_smtp_inbox").fetchall(),[(message,),(message,)])
                finally:
                    server.terminate();server.wait(timeout=10);server.stderr.close()
    def test_auth_and_ambiguous_acknowledgement(self):
        import base64, threading
        with tempfile.TemporaryDirectory() as directory:
            d=pathlib.Path(directory)
            cert,key=d/"cert.pem",d/"key.pem"
            subprocess.run(["openssl","req","-x509","-newkey","rsa:2048","-nodes","-days","1",
                "-subj","/CN=localhost","-addext","subjectAltName=DNS:localhost",
                "-keyout",str(key),"-out",str(cert)],check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            msg=d/"m.eml";msg.write_bytes(b"From: a@example.test\r\nTo: b@example.test\r\n\r\nhello\r\n")
            ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            ctx.load_cert_chain(cert,key)
            env=dict(os.environ,SSL_CERT_FILE=str(cert),NOEMAILER_SMTP_USER="local-test",NOEMAILER_SMTP_PASSWORD="test-secret")
            for final in (b"250 accepted\r\n", b"451 retry\r\n", None):
                listener=socket.socket()
                listener.bind(("127.0.0.1",0));listener.listen(1);listener.settimeout(10)
                port=listener.getsockname()[1]
                errors=[]
                def peer():
                    try:
                        raw,_=listener.accept();raw.settimeout(10)
                        with ctx.wrap_socket(raw,server_side=True) as conn:
                            with conn.makefile("rb") as reader:
                                conn.sendall(b"220 local test\r\n")
                                self.assertTrue(reader.readline().startswith(b"EHLO "))
                                conn.sendall(b"250-local test\r\n250 AUTH PLAIN\r\n")
                                auth=reader.readline().strip().split()
                                self.assertEqual(auth[:2],[b"AUTH",b"PLAIN"])
                                self.assertEqual(base64.b64decode(auth[2]),b"\x00local-test\x00test-secret")
                                conn.sendall(b"235 authenticated\r\n")
                                self.assertEqual(reader.readline(),b"MAIL FROM:<a@example.test>\r\n")
                                conn.sendall(b"250 OK\r\n")
                                self.assertEqual(reader.readline(),b"RCPT TO:<b@example.test>\r\n")
                                conn.sendall(b"250 OK\r\n")
                                self.assertEqual(reader.readline(),b"DATA\r\n")
                                conn.sendall(b"354 continue\r\n")
                                while True:
                                    line=reader.readline()
                                    if not line:raise AssertionError("missing terminator")
                                    if line==b".\r\n":break
                                if final is not None:
                                    conn.sendall(final)
                                    if final.startswith(b"250"):
                                        self.assertEqual(reader.readline(),b"QUIT\r\n")
                                        conn.sendall(b"221 bye\r\n")
                    except BaseException as exc:
                        errors.append(exc)
                    finally:
                        listener.close()
                thread=threading.Thread(target=peer,daemon=True);thread.start()
                try:
                    result=subprocess.run([str(BIN),"send","localhost",str(port),"implicit","a@example.test","b@example.test",str(msg)],
                        env=env,capture_output=True,text=True,timeout=20)
                finally:
                    thread.join(timeout=12)
                self.assertFalse(thread.is_alive())
                self.assertEqual(errors,[])
                expected=250 if final and final.startswith(b"250") else 451 if final else -3
                self.assertIn(f"SMTP result: {expected}",result.stdout)
                self.assertEqual(result.returncode,0 if expected==250 else 3 if expected==-3 else 1)
if __name__=="__main__":unittest.main()
