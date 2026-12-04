# SPDX-License-Identifier: MIT OR Apache-2.0
"""Standard-library Python client for the versioned HTTP API."""
import json
import urllib.request
import urllib.error
import urllib.parse

class APIError(RuntimeError):
    def __init__(self,status,code,retryable=False):
        self.status,self.code,self.retryable=status,code,retryable
        super().__init__(code)

class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self,*args,**kwargs):
        raise APIError(0,"redirect_denied")

class Client:
    def __init__(self,base_url,token,timeout=15):
        u=urllib.parse.urlsplit(base_url)
        if (not u.hostname or u.username or u.password or u.query or u.fragment or u.path not in ("","/")
            or (u.scheme!="https" and not (u.scheme=="http" and u.hostname in ("localhost","127.0.0.1","::1")))):
            raise ValueError("HTTPS or local HTTP endpoint required")
        if not isinstance(token,str) or len(token)<32 or any(ord(c)<33 or ord(c)>126 for c in token):
            raise ValueError("invalid token")
        if not 0<timeout<=60:
            raise ValueError("invalid timeout")
        self.base,self.token,self.timeout=base_url.rstrip("/"),token,timeout
        self.opener=urllib.request.build_opener(NoRedirect())
    def _request(self,path,payload=None):
        req=urllib.request.Request(self.base+path,
          data=None if payload is None else json.dumps(payload,allow_nan=False).encode(),
          headers={"Authorization":"Bearer "+self.token,"Content-Type":"application/json",
                   "Accept":"application/json"})
        try:
            with self.opener.open(req,timeout=self.timeout) as response:
                raw=response.read(1024*1024+1)
        except urllib.error.HTTPError as exc:
            with exc:
                try:
                    error=json.loads(exc.read(16384))["error"]
                except (ValueError,KeyError,TypeError):
                    error={}
            raise APIError(exc.code,error.get("code","http_error"),error.get("retryable",False)) from None
        if len(raw)>1024*1024:
            raise APIError(0,"response_too_large")
        value=json.loads(raw)
        return value.get("data",value)
    def health(self):
        return self._request("/v1/health")
    def draft(self,draft_id,sender,to,subject,text):
        return self._request("/v1/drafts",dict(draft_id=draft_id,sender=sender,to=to,subject=subject,text=text))
    def submit(self,draft_id):
        return self._request("/v1/drafts/submit",{"draft_id":draft_id})
    def status(self,draft_id):
        return self._request("/v1/drafts/status",{"draft_id":draft_id})
    def inbox_list(self,limit=20):
        return self._request("/v1/inbox/list",{"limit":limit})
    def inbox_read(self,message_id):
        return self._request("/v1/inbox/read",{"message_id":message_id})
