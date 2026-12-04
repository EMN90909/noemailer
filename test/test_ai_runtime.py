# SPDX-License-Identifier: MIT OR Apache-2.0
import sys, unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'runtime'))
from noemailer_ai import MCP, Provider, analyze, cosine, parse_mime, search, validate_result
from unittest.mock import patch

class Fake:
    def complete(self,task,data): return {'subject':'Hello','body':'Draft'}
    def embed(self,text): return [0.,1.] if text=='other' else [1.,0.]

class Tests(unittest.TestCase):
    def test_compose(self): self.assertEqual(analyze(Fake(),'compose',{})['body'],'Draft')
    def test_header(self):
        with self.assertRaises(ValueError): validate_result('compose',{}, {'subject':'x\nBcc: x','body':'x'})
    def test_extract(self):
        self.assertEqual(validate_result('extract',{'schema':{'n':'integer'}},{'n':2}),{'n':2})
        with self.assertRaises(ValueError): validate_result('extract',{'schema':{'n':'integer'}},{'n':True})
    def test_mime(self): self.assertEqual(parse_mime(b'Subject: Hi\r\n\r\nHello')['body'],'Hello')
    def test_search(self): self.assertEqual(search(Fake(),'query',[{'id':'a','text':'other'},{'id':'b','text':'same'}])[0]['id'],'b')
    def test_cosine(self):
        self.assertAlmostEqual(cosine([1,0],[1,1]),2**-.5)
        with self.assertRaises(ValueError): cosine([0],[1])
    def test_mcp(self):
        m=MCP(Fake())
        def req(method,params=None): return m.dispatch({'jsonrpc':'2.0','id':1,'method':method,'params':params or {}})
        self.assertIn('error',req('tools/list'))
        self.assertIn('result',req('initialize'))
        self.assertIsNone(m.dispatch({'jsonrpc':'2.0','method':'notifications/initialized'}))
        with patch.dict('os.environ',{'NOEMAILER_AGENT_QUEUE_PATH':'','NOEMAILER_AGENT_INBOX_PATH':''}):
            self.assertEqual(len(req('tools/list')['result']['tools']),15)
        self.assertIn('Draft',req('tools/call',{'name':'compose','arguments':{'data':{}}})['result']['content'][0]['text'])
        self.assertIn('error',req('tools/call',{'name':'send'}))
    def test_providers(self):
        for kind,response in [('openai',{'choices':[{'message':{'content':'{"subject":"x","body":"y"}'}}]}),('knurl',{'choices':[{'message':{'content':'{"subject":"x","body":"y"}'}}]}),('ollama',{'message':{'content':'{"subject":"x","body":"y"}'}}),('anthropic',{'content':[{'type':'text','text':'{"subject":"x","body":"y"}'}]}),('gemini',{'candidates':[{'content':{'parts':[{'text':'{"subject":"x","body":"y"}'}]}}]})]:
            with self.subTest(kind=kind),patch.object(Provider,'request',return_value=response): self.assertEqual(analyze(Provider(kind,'m'),'compose',{})['body'],'y')
    def test_endpoint(self):
        with self.assertRaises(ValueError): Provider('openai','m',base='http://example.com').request('/x',{})

if __name__=='__main__': unittest.main()
