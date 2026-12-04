# SPDX-License-Identifier: MIT OR Apache-2.0
import sys
from pathlib import Path
import unittest
from unittest.mock import patch
import tempfile
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"runtime"))
from mail_mcp import call
from delivery_queue import DeliveryQueue
from smtp_transport import compose

class MCPTests(unittest.TestCase):
    def test_preview_no_bcc(self):
        preview=call("preview_message",{"sender":"a@example.com","to":["b@example.com"],"bcc":["c@example.com"]})
        self.assertEqual(preview["recipient_count"],2)
        self.assertNotIn("Bcc:",preview["mime"])
    def test_queue_read_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/"queue.sqlite"
            q=DeliveryQueue(p)
            q.enqueue(compose("a@example.com","b@example.com"))
            with patch.dict("os.environ",{"NOEMAILER_QUEUE_PATH":str(p)}):
                self.assertEqual(call("queue_status",{})["counts"]["pending"],1)
                with self.assertRaises(ValueError):
                    call("queue_status",{"path":"/etc/passwd"})
    def test_no_send(self):
        with self.assertRaises(ValueError):
            call("send",{})
