# SPDX-License-Identifier: MIT OR Apache-2.0
import asyncio
import sys
from pathlib import Path
import tempfile
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"runtime"))
from inbound_smtp import Inbox, SMTPServer

class InboundTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.tmp=tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.inbox=Inbox(Path(self.tmp.name)/"inbox.sqlite")
        self.smtp=SMTPServer(self.inbox,["local@example.com"],port=0,max_connections=64)
        server=await self.smtp.start()
        self.port=server.sockets[0].getsockname()[1]
    async def asyncTearDown(self):
        await self.smtp.close()
    async def client(self, i):
        r,w=await asyncio.open_connection("127.0.0.1",self.port)
        async def send(cmd,code):
            w.write(cmd+b"\r\n")
            await w.drain()
            row=await asyncio.wait_for(r.readline(),5)
            while row[3:4]==b"-":
                row=await asyncio.wait_for(r.readline(),5)
            self.assertTrue(row.startswith(code),row)
        try:
            self.assertTrue((await r.readline()).startswith(b"220"))
            await send(b"EHLO test",b"250")
            await send(b"MAIL FROM:<sender@example.com>",b"250")
            await send(b"RCPT TO:<other@example.net>",b"550")
            await send(b"RCPT TO:<local@example.com>",b"250")
            await send(b"DATA",b"354")
            await send(b"Subject: local\r\n\r\n..dot "+str(i).encode()+b"\r\n.",b"250")
            await send(b"QUIT",b"221")
        finally:
            w.close()
            await w.wait_closed()
    async def test_parallel_delivery_and_no_relay(self):
        await asyncio.gather(*(self.client(i) for i in range(32)))
        with self.inbox.db() as db:
            rows=db.execute("SELECT recipients,data FROM inbox").fetchall()
        self.assertEqual(len(rows),32)
        for targets,data in rows:
            self.assertEqual(targets,'["local@example.com"]')
            self.assertIn(b"\r\n.dot ",data)
    async def test_reject_public_plaintext(self):
        with self.assertRaises(ValueError):
            SMTPServer(self.inbox,["local@example.com"],host="0.0.0.0")
