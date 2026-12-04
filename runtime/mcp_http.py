# SPDX-License-Identifier: MIT OR Apache-2.0
"""Authenticated JSON-only Streamable HTTP MCP, 2025-11-25 transport profile."""
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
import os
import json
import secrets
import hmac
import ssl
import threading
import time
if __package__:
    from .noemailer_ai import MCP, Provider, MAX
else:
    from noemailer_ai import MCP, Provider, MAX

VERSION="2025-11-25"
class Server(ThreadingHTTPServer):
    daemon_threads=True
    def __init__(self,address,handler,token,origins,provider):
        if len(token)<32:
            raise ValueError("configure a random bearer token of at least 32 characters")
        self.token,self.origins,self.provider=token,origins,provider
        self.sessions={}
        self.lock=threading.Lock()
        self.slots=threading.BoundedSemaphore(32)
        super().__init__(address,handler)
    def process_request(self,request,address):
        if not self.slots.acquire(blocking=False):
            self.shutdown_request(request)
            return
        try:
            super().process_request(request,address)
        except BaseException:
            self.slots.release()
            raise
    def process_request_thread(self,request,address):
        try:
            super().process_request_thread(request,address)
        finally:
            self.slots.release()

class Handler(BaseHTTPRequestHandler):
    protocol_version="HTTP/1.0"
    def setup(self):
        self.request.settimeout(15)
        super().setup()
    def log_message(self,*args):
        pass
    def respond(self,status,obj=None,session=None):
        body=json.dumps(obj,ensure_ascii=True).encode() if obj is not None else b""
        self.send_response(status)
        if body:
            self.send_header("Content-Type","application/json")
        if session:
            self.send_header("Mcp-Session-Id",session)
        self.send_header("Cache-Control","no-store")
        self.send_header("Content-Length",str(len(body)))
        self.end_headers()
        if body:
            self.wfile.write(body)
    def check(self):
        if self.path!="/mcp":
            self.respond(404)
            return False
        origin=self.headers.get("Origin")
        if origin is not None and origin not in self.server.origins:
            self.respond(403)
            return False
        supplied=self.headers.get("Authorization","")
        if not hmac.compare_digest(supplied.encode(),("Bearer "+self.server.token).encode()):
            self.respond(401)
            return False
        return True
    def do_GET(self):
        if self.check():
            self.respond(405)
    def do_DELETE(self):
        if not self.check():
            return
        key=self.headers.get("Mcp-Session-Id")
        with self.server.lock:
            entry=self.server.sessions.pop(key,None)
        self.respond(204 if entry else 404)
    def do_POST(self):
        if not self.check():
            return
        if self.headers.get_content_type()!="application/json" or self.headers.get("Transfer-Encoding"):
            self.respond(415)
            return
        accepts=self.headers.get("Accept","")
        if "application/json" not in accepts or "text/event-stream" not in accepts:
            self.respond(406)
            return
        try:
            n=int(self.headers["Content-Length"])
            if not 0<n<=min(MAX,1024*1024):
                raise ValueError
            req=json.loads(self.rfile.read(n))
            if not isinstance(req,dict) or req.get("jsonrpc")!="2.0":
                raise ValueError
        except (TypeError,ValueError,UnicodeError):
            self.respond(400,{"jsonrpc":"2.0","id":None,"error":{"code":-32700,"message":"Invalid request"}})
            return
        method=req.get("method")
        if method=="initialize":
            if "id" not in req or self.headers.get("Mcp-Session-Id"):
                self.respond(400);return
            session=secrets.token_hex(32)
            instance=MCP(self.server.provider)
            result=instance.dispatch(req)
            if not result or "error" in result:
                self.respond(400,result);return
            # Current service explicitly negotiates only the pinned profile.
            if result.get("result",{}).get("protocolVersion")!=VERSION:
                self.respond(500);return
            with self.server.lock:
                now=time.monotonic()
                self.server.sessions={k:v for k,v in self.server.sessions.items() if now-v[2]<1800}
                if len(self.server.sessions)>=256:
                    self.respond(503);return
                self.server.sessions[session]=(instance,threading.Lock(),now)
            self.respond(200,result,session)
            return
        if self.headers.get("MCP-Protocol-Version",VERSION)!=VERSION:
            self.respond(400);return
        key=self.headers.get("Mcp-Session-Id")
        with self.server.lock:
            entry=self.server.sessions.get(key)
            if entry and time.monotonic()-entry[2]<1800:
                self.server.sessions[key]=(entry[0],entry[1],time.monotonic())
            else:
                entry=None
                self.server.sessions.pop(key,None)
        if not entry:
            self.respond(404);return
        with entry[1]:
            result=entry[0].dispatch(req)
        self.respond(202 if result is None else 200,result)

def main():
    import argparse
    p=argparse.ArgumentParser()
    p.add_argument("--host",default="127.0.0.1")
    p.add_argument("--port",type=int,default=8765)
    p.add_argument("--cert")
    p.add_argument("--key")
    p.add_argument("--trusted-proxy",action="store_true",help="Private network behind trusted TLS proxy only")
    a=p.parse_args()
    if bool(a.cert)!=bool(a.key) or (a.host not in ("127.0.0.1","::1","localhost") and not a.cert and not a.trusted_proxy):
        p.error("remote bind requires TLS cert and key or explicitly trusted proxy")
    provider=Provider(os.getenv("NOEMAILER_PROVIDER","ollama"),os.getenv("NOEMAILER_MODEL",""),
        os.getenv("NOEMAILER_API_KEY",""),os.getenv("NOEMAILER_BASE_URL",""),os.getenv("NOEMAILER_EMBEDDING_MODEL",""))
    origins={x.strip() for x in os.getenv("NOEMAILER_MCP_ORIGINS","").split(",") if x.strip()}
    with Server((a.host,a.port),Handler,os.environ["NOEMAILER_MCP_TOKEN"],origins,provider) as server:
        if a.cert:
            context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.minimum_version=ssl.TLSVersion.TLSv1_2
            context.load_cert_chain(a.cert,a.key)
            # TLS handshake bounded before serving requests; reverse proxy rate limits recommended.
            server.socket.settimeout(15)
            server.socket=context.wrap_socket(server.socket,server_side=True)
        server.serve_forever()

if __name__=="__main__":
    main()
