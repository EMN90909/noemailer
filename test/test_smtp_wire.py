# SPDX-License-Identifier: MIT OR Apache-2.0
"""Real local TLS SMTP wire test; no external recipients or credentials."""
import shutil
import socketserver
import ssl
import subprocess
import tempfile
import threading
import unittest
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "runtime"))
from smtp_transport import compose, SMTPConfig, SMTPPool

class Handler(socketserver.StreamRequestHandler):
    def handle(self):
        self.wfile.write(b"220 localhost ESMTP test\r\n")
        self.wfile.flush()
        while True:
            line = self.rfile.readline(1025)
            if not line:
                return
            self.server.commands.append(line)
            command = line.split(b" ", 1)[0].strip().upper()
            if command == b"EHLO":
                answer = b"250-localhost\r\n250 SIZE 1000000\r\n"
            elif command in (b"MAIL", b"RCPT", b"NOOP"):
                answer = b"250 OK\r\n"
            elif command == b"DATA":
                self.wfile.write(b"354 end with dot\r\n")
                self.wfile.flush()
                data = []
                while True:
                    row = self.rfile.readline(1025)
                    if not row:
                        return
                    if row == b".\r\n":
                        break
                    data.append(row)
                self.server.messages.append(b"".join(data))
                answer = b"250 queued\r\n"
            else:
                answer = b"500 unsupported\r\n"
            self.wfile.write(answer)
            self.wfile.flush()

class TLSServer(socketserver.ThreadingTCPServer):
    daemon_threads = True
    def get_request(self):
        sock, address = super().get_request()
        sock.settimeout(5)
        try:
            return self.context.wrap_socket(sock, server_side=True), address
        except BaseException:
            sock.close()
            raise

@unittest.skipUnless(shutil.which("openssl"), "openssl required for local TLS certificate")
class WireTest(unittest.TestCase):
    def test_verified_tls_data_and_pool(self):
        with tempfile.TemporaryDirectory() as tmp:
            cert, key = Path(tmp)/"cert.pem", Path(tmp)/"key.pem"
            subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048",
                "-nodes", "-days", "1", "-subj", "/CN=localhost",
                "-addext", "subjectAltName=DNS:localhost",
                "-keyout", str(key), "-out", str(cert)], check=True,
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=20)
            with TLSServer(("127.0.0.1", 0), Handler) as server:
                server.context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                server.context.load_cert_chain(cert, key)
                server.commands, server.messages = [], []
                thread = threading.Thread(target=server.serve_forever, daemon=True)
                thread.start()
                try:
                    config = SMTPConfig("localhost", port=server.server_address[1],
                        mode="implicit", timeout=5, ca_file=str(cert))
                    message = compose("a@example.com", "b@example.com",
                        bcc="c@example.com", subject="wire", text=".leading dot")
                    with SMTPPool(config, max_connections=1) as pool:
                        self.assertEqual(pool.send(message).code, 250)
                        self.assertEqual(pool.send(message).code, 250)
                    self.assertEqual(len(server.messages), 2)
                    self.assertIn(b"\r\n..leading", server.messages[0])
                    self.assertNotIn(b"Bcc:", server.messages[0])
                    self.assertEqual(sum(x.lower().startswith(b"ehlo ") for x in server.commands), 1)
                finally:
                    server.shutdown()
                    thread.join(timeout=5)
