# SPDX-License-Identifier: MIT OR Apache-2.0
import concurrent.futures
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"runtime"))
from agent_workflow import AgentStore, AgentError
from delivery_queue import DeliveryQueue
from noemailer_ai import MCP

class AgentTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name)/"queue.sqlite"
        DeliveryQueue(self.path)
        env = patch.dict(os.environ,{"NOEMAILER_AGENT_QUEUE_PATH":str(self.path),
            "NOEMAILER_AGENT_SENDERS":"a@example.com","NOEMAILER_AGENT_RECIPIENTS":"b@example.com",
            "NOEMAILER_DKIM_KEY_FILE":"","NOEMAILER_DKIM_DOMAIN":"","NOEMAILER_DKIM_SELECTOR":""})
        env.start()
        self.addCleanup(env.stop)
        self.store = AgentStore(self.path)
        self.key = "request_1234567890"
        self.msg = {"sender":"a@example.com","to":["b@example.com"],"subject":"Hello","text":"Test"}

    def approve(self):
        draft = self.store.draft(self.key,self.msg)
        return self.store.decide(self.key,draft["digest"],True)

    def test_approval_and_replay(self):
        draft = self.store.draft(self.key,self.msg)
        self.assertEqual(draft,self.store.draft(self.key,self.msg))
        with self.assertRaisesRegex(AgentError,"idempotency_conflict"):
            self.store.draft(self.key,{**self.msg,"text":"different"})
        with self.assertRaisesRegex(AgentError,"approval_required"):
            self.store.submit(self.key)
        with self.assertRaisesRegex(AgentError,"digest_mismatch"):
            self.store.decide(self.key,"wrong",True)
        self.store.decide(self.key,draft["digest"],True)
        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
            outcomes = list(pool.map(lambda _:AgentStore(self.path).submit(self.key),range(16)))
        self.assertEqual(len({r["queue_id"] for r in outcomes}),1)
        self.assertEqual(DeliveryQueue(self.path).status()["pending"],1)
        self.assertEqual(AgentStore(self.path).status(self.key)["state"],"submitted")

    def test_revoke_and_reject(self):
        self.approve()
        with patch.dict(os.environ,{"NOEMAILER_AGENT_RECIPIENTS":""}):
            with self.assertRaisesRegex(AgentError,"recipient_denied"):
                self.store.submit(self.key)
        key = "request_reject_123"
        d = self.store.draft(key,self.msg)
        self.store.decide(key,d["digest"],False)
        with self.assertRaisesRegex(AgentError,"approval_required"):
            self.store.submit(key)
        self.assertEqual(DeliveryQueue(self.path).status()["pending"],0)

    def test_rollback(self):
        self.approve()
        with patch.object(DeliveryQueue,"enqueue_in_transaction",side_effect=RuntimeError("fault")):
            with self.assertRaises(RuntimeError):
                self.store.submit(self.key)
        self.assertEqual(self.store.status(self.key)["state"],"approved")
        self.assertEqual(DeliveryQueue(self.path).status()["pending"],0)
        self.store.submit(self.key)

    def test_status_uncertain_and_purge(self):
        self.approve()
        submitted = self.store.submit(self.key)
        q = DeliveryQueue(self.path)
        jid,token,attempts,_ = q.claim()
        q.finish(jid,token,attempts,"uncertain")
        self.assertEqual(self.store.status(self.key)["delivery"]["uncertain"],1)
        q.resolve_uncertain(jid,delivered=False)
        q.purge_completed(float("inf"))
        status = self.store.submit(self.key)
        self.assertEqual(status["queue_id"],submitted["queue_id"])
        self.assertFalse(status["delivery_record_complete"])
        self.assertEqual(q.status()["pending"],0)

    def test_mcp_boundary(self):
        m = MCP(None)
        def req(method,params):
            return m.dispatch({"jsonrpc":"2.0","id":1,"method":method,"params":params})
        req("initialize",{})
        m.dispatch({"jsonrpc":"2.0","method":"notifications/initialized"})
        names = {t["name"] for t in req("tools/list",{})["result"]["tools"]}
        self.assertIn("agent_submit",names)
        self.assertNotIn("agent_approve",names)
        result = req("tools/call",{"name":"agent_draft","arguments":{"draft_id":self.key,**self.msg}})["result"]
        self.assertEqual(result["structuredContent"]["state"],"draft")
        failure = req("tools/call",{"name":"agent_submit","arguments":{"draft_id":self.key}})["result"]
        self.assertEqual(failure["structuredContent"]["code"],"approval_required")
        self.assertTrue(failure["isError"])
        with patch.dict(os.environ,{"NOEMAILER_AGENT_QUEUE_PATH":""}):
            self.assertNotIn("agent_submit",{t["name"] for t in req("tools/list",{})["result"]["tools"]})
