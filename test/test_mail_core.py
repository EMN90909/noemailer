# SPDX-License-Identifier: MIT OR Apache-2.0
import sys, unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'runtime'))
from mail_core import compose,send_approved,receive_uid
from noemailer_ai import parse_mime
from unittest.mock import patch
class MailTests(unittest.TestCase):
    def test_multipart(self):
        m=compose('a@example.com','b@example.com','Hi','hello','<p>hello</p>',[('x.txt',b'abc','text','plain')])
        self.assertEqual(parse_mime(m.as_bytes())['attachments'],['x.txt'])
    def test_injection(self):
        with self.assertRaises(ValueError): compose('a@example.com','b@example.com','x\nBcc: c','hi')
    def test_send_approval(self):
        m=compose('a@example.com','b@example.com','Hi','hello')
        with self.assertRaises(PermissionError): send_approved(m,'localhost',465,'','',{'b@example.com'})
        with patch('mail_core.smtplib.SMTP_SSL') as c:
            send_approved(m,'localhost',465,'','',{'b@example.com'},True)
            c.return_value.__enter__.return_value.send_message.assert_called_once()
    def test_receive(self):
        with patch('mail_core.imaplib.IMAP4_SSL') as c:
            client=c.return_value.__enter__.return_value
            client.select.return_value=('OK',[])
            client.uid.return_value=('OK',[(b'1',b'Subject: hi\r\n\r\nhello')])
            self.assertEqual(receive_uid('localhost',993,'u','p',1)['body'],'hello')
            client.select.assert_called_with('INBOX',readonly=True)
if __name__=='__main__': unittest.main()
