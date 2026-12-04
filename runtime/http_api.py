# SPDX-License-Identifier: MIT OR Apache-2.0
"""Versioned language-neutral API; no direct send or operator approval endpoint."""
import argparse
import hmac
import json
import os
import ssl
from http.server import BaseHTTPRequestHandler
if __package__:
    from .mcp_http import Server
    from . import agent_workflow, agent_inbox, mail_mcp
else:
    from mcp_http import Server
    import agent_workflow, agent_inbox, mail_mcp

ROUTES = {
    "/v1/drafts":(agent_workflow,"agent_draft"),
    "/v1/drafts/submit":(agent_workflow,"agent_submit"),
    "/v1/drafts/status":(agent_workflow,"agent_status"),
    "/v1/inbox/list":(agent_inbox,"agent_inbox_list"),
    "/v1/inbox/read":(agent_inbox,"agent_inbox_read"),
    "/v1/mailboxes/validate":(mail_mcp,"validate_mailbox"),
    "/v1/messages/preview":(mail_mcp,"preview_message"),
}
MAX=256000
class Handler(BaseHTTPRequestHandler):
    protocol_version="HTTP/1.0"
    def setup(self):
        self.request.settimeout(15)
        super().setup()
    def log_message(self,*args):
        pass
    def reply(self,status,value):
        body=json.dumps(value,ensure_ascii=True,allow_nan=False).encode()
        self.send_response(status)
        self.send_header("Content-Type","application/json")
        self.send_header("Cache-Control","no-store")
        self.send_header("X-Content-Type-Options","nosniff")
        self.send_header("Content-Length",str(len(body)))
        self.end_headers()
        self.wfile.write(body)
    def error(self,status,code,retryable=False):
        self.reply(status,{"error":{"code":code,"retryable":retryable}})
    def authorized(self):
        if self.headers.get("Origin") is not None:
            self.error(403,"origin_denied")
            return False
        value=self.headers.get("Authorization","")
        if not hmac.compare_digest(value.encode(),("Bearer "+self.server.token).encode()):
            self.error(401,"unauthorized")
            return False
        return True
    def do_GET(self):
        if not self.authorized():
            return
        if self.path=="/v1/health":
            self.reply(200,{"status":"ok","api_version":"v1","runtime":"reference",
              "agent_queue_configured":bool(os.getenv("NOEMAILER_AGENT_QUEUE_PATH")),
              "agent_inbox_configured":bool(os.getenv("NOEMAILER_AGENT_INBOX_PATH"))})
        else:
            self.error(404,"not_found")
    def do_POST(self):
        if not self.authorized():
            return
        route=ROUTES.get(self.path)
        if route is None:
            self.error(404,"not_found")
            return
        if self.headers.get_content_type()!="application/json" or self.headers.get("Transfer-Encoding"):
            self.error(415,"unsupported_media_type")
            return
        try:
            lengths=self.headers.get_all("Content-Length") or []
            if len(lengths)!=1 or not lengths[0].isascii() or not lengths[0].isdigit():
                raise ValueError()
            n=int(lengths[0])
            if not 0<n<=MAX:
                self.error(413,"invalid_size")
                return
            raw=self.rfile.read(n)
            if len(raw)!=n:
                raise ValueError()
            def reject_constant(value):
                raise ValueError("nonfinite JSON")
            def unique(pairs):
                result={}
                for k,v in pairs:
                    if k in result:
                        raise ValueError("duplicate JSON field")
                    result[k]=v
                return result
            args=json.loads(raw.decode("utf-8"),parse_constant=reject_constant,object_pairs_hook=unique)
            if not isinstance(args,dict):
                raise ValueError()
        except (ValueError,UnicodeError,RecursionError,TimeoutError):
            self.error(400,"invalid_json")
            return
        try:
            module,name=route
            self.reply(200,{"data":module.call(name,args)})
        except agent_workflow.AgentError as e:
            code=e.code
            status=({"not_found":404,"approval_required":409,"idempotency_conflict":409,
                     "sender_denied":403,"recipient_denied":403,"queue_full":429,
                     "draft_capacity":429,"agent_workflow_disabled":503,"inbox_disabled":503,
                     "queue_unavailable":503,"unsupported_queue":503,
                     "signing_configuration":503}).get(code,400)
            self.error(status,code,code=="queue_full")
        except (ValueError,TypeError,UnicodeError,KeyError):
            self.error(400,"invalid_arguments")
        except Exception:
            self.error(503,"service_unavailable",True)

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--host",default="127.0.0.1")
    p.add_argument("--port",type=int,default=8780)
    p.add_argument("--cert")
    p.add_argument("--key")
    p.add_argument("--trusted-proxy",action="store_true",
                   help="Plain HTTP on a private network behind a trusted TLS proxy only")
    a=p.parse_args()
    if bool(a.cert)!=bool(a.key):
        p.error("certificate and key required together")
    if a.host not in ("127.0.0.1","localhost") and not a.cert and not a.trusted_proxy:
        p.error("remote bind requires TLS or explicitly trusted private network")
    token=os.environ.get("NOEMAILER_API_TOKEN","")
    with Server((a.host,a.port),Handler,token,set(),None) as server:
        if a.cert:
            ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            ctx.minimum_version=ssl.TLSVersion.TLSv1_2
            ctx.load_cert_chain(a.cert,a.key)
            server.socket.settimeout(15)
            server.socket=ctx.wrap_socket(server.socket,server_side=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass

if __name__=="__main__":
    main()
