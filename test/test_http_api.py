# SPDX-License-Identifier: MIT OR Apache-2.0
import os,sys,tempfile,threading,unittest
from pathlib import Path
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"runtime"))
from http_api import Handler, Server
from client import Client, APIError
from delivery_queue import DeliveryQueue
from agent_workflow import AgentStore

class APITest(unittest.TestCase):
    def test_approval_auth_and_retry(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/"queue.sqlite"
            DeliveryQueue(path)
            token="a"*64
            with patch.dict(os.environ,{"NOEMAILER_AGENT_QUEUE_PATH":str(path),
                "NOEMAILER_AGENT_SENDERS":"agent@example.com","NOEMAILER_AGENT_RECIPIENTS":"recipient@example.net",
                "NOEMAILER_DKIM_KEY_FILE":"","NOEMAILER_DKIM_DOMAIN":"","NOEMAILER_DKIM_SELECTOR":""}):
                with Server(("127.0.0.1",0),Handler,token,set(),None) as server:
                    thread=threading.Thread(target=server.serve_forever,daemon=True)
                    thread.start()
                    try:
                        url="http://127.0.0.1:"+str(server.server_port)
                        c=Client(url,token)
                        self.assertEqual(c.health()["status"],"ok")
                        with self.assertRaises(APIError) as auth:
                            Client(url,"b"*64).health()
                        self.assertEqual(auth.exception.status,401)
                        key="request_1234567890"
                        d=c.draft(key,"agent@example.com",["recipient@example.net"],"Hello","Test")
                        with self.assertRaises(APIError) as denied:
                            c.submit(key)
                        self.assertEqual(denied.exception.code,"approval_required")
                        AgentStore(path).decide(key,d["digest"],True)
                        a=c.submit(key)
                        b=c.submit(key)
                        self.assertEqual(a["queue_id"],b["queue_id"])
                        self.assertEqual(c.status(key)["delivery"]["pending"],1)
                    finally:
                        server.shutdown()
                        thread.join(5)
