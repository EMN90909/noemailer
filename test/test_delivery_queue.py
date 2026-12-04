# SPDX-License-Identifier: MIT OR Apache-2.0
import sys
from pathlib import Path
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from unittest.mock import Mock
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"runtime"))
from smtp_transport import compose, DeliveryError, Delivery, RecipientReply
from delivery_queue import DeliveryQueue, QueueFull

class QueueTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path=Path(self.tmp.name)/"queue.sqlite"
        self.q=DeliveryQueue(self.path)
    def msg(self, targets=("b@example.com","c@example.com")):
        return compose("a@example.com",targets,subject="hello",text="body")
    def test_reopen_and_partial(self):
        self.q.enqueue(self.msg())
        q=DeliveryQueue(self.path)
        self.assertEqual(q.status()["pending"],2)
        transport=Mock()
        def send(msg):
            target=msg.recipients[0]
            if target=="c@example.com":
                raise DeliveryError("RCPT TO",450)
            return Delivery(msg.message_id,(RecipientReply(target,250,b"OK"),),(),250,b"queued")
        transport.send.side_effect=send
        self.assertTrue(q.deliver_one(transport))
        self.assertTrue(q.deliver_one(transport))
        self.assertEqual(q.status()["sent"],1)
        self.assertEqual(q.status()["pending"],1)
        self.assertFalse(q.deliver_one(transport))
    def test_interruption_and_stale_token(self):
        self.q.enqueue(self.msg(("b@example.com",)))
        jid,token,attempts,_=self.q.claim()
        self.assertEqual(DeliveryQueue(self.path).recover_stopped_workers(),1)
        self.assertIsNone(self.q.claim())
        self.assertEqual(self.q.status()["uncertain"],1)
        with self.assertRaises(RuntimeError):
            self.q.finish(jid,token,attempts,"sent")
        self.q.resolve_uncertain(jid,delivered=True)
        self.assertEqual(self.q.status()["sent"],1)
    def test_uncertain_data_never_retries(self):
        self.q.enqueue(self.msg(("b@example.com",)))
        t=Mock()
        t.send.side_effect=DeliveryError("DATA",uncertain=True)
        self.q.deliver_one(t)
        self.assertEqual(self.q.status()["uncertain"],1)
        self.assertIsNone(self.q.claim())
    def test_concurrent_claims(self):
        for _ in range(40):
            self.q.enqueue(self.msg())
        def claim(_):
            job=self.q.claim()
            if job:
                jid,token,attempts,_=job
                self.q.finish(jid,token,attempts,"sent",250)
                return jid
        with ThreadPoolExecutor(max_workers=16) as e:
            ids=list(e.map(claim,range(80)))
        self.assertNotIn(None,ids)
        self.assertEqual(len(set(ids)),80)
        self.assertEqual(self.q.status()["sent"],80)
    def test_capacity_and_purge(self):
        q=DeliveryQueue(self.path,max_jobs=1)
        with self.assertRaises(QueueFull):
            q.enqueue(self.msg())
        self.assertEqual(q.status()["pending"],0)
        q.enqueue(self.msg(("b@example.com",)))
        jid,token,attempts,_=q.claim()
        q.finish(jid,token,attempts,"sent")
        import time
        self.assertEqual(q.purge_completed(time.time()+1),1)
        self.assertEqual(q.status()["sent"],0)
