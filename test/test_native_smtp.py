#!/usr/bin/env python3
# Development test only. No Python runtime dependency in the native mailer.
import os, pathlib, socket, sqlite3, ssl, subprocess, tempfile, time, unittest, smtplib
ROOT=pathlib.Path(__file__).resolve().parents[1]
BIN=ROOT/"build/noemailer-smtp"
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
if __name__=="__main__":unittest.main()
