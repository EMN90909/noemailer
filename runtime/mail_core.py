# SPDX-License-Identifier: MIT OR Apache-2.0
"""Explicit transport calls. Never invoked by untrusted email or model output."""
import imaplib, smtplib, ssl, re
from email.message import EmailMessage
from email import policy
from email.utils import formatdate, make_msgid
if __package__:
    from .noemailer_ai import parse_mime, MAX
else:
    from noemailer_ai import parse_mime, MAX

MAILBOX=re.compile(r'[A-Za-z0-9.!#$%&\'*+/=?^_`{|}~-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}')

def address(value):
    if not isinstance(value,str) or len(value)>254 or not MAILBOX.fullmatch(value) or '..' in value: raise ValueError('invalid mailbox')
    return value

def compose(sender, recipient, subject, body, html=None, attachments=()):
    if not isinstance(subject,str) or any(c in subject for c in '\r\n\x00'): raise ValueError('invalid subject')
    if not isinstance(body,str) or len(body.encode())>MAX: raise ValueError('invalid body')
    msg=EmailMessage(policy=policy.SMTP)
    msg['From']=address(sender); msg['To']=address(recipient); msg['Subject']=subject
    msg['Date']=formatdate(localtime=False); msg['Message-ID']=make_msgid(domain=sender.split('@')[1])
    msg.set_content(body)
    if html is not None: msg.add_alternative(html,subtype='html')
    for filename,content,maintype,subtype in attachments:
        msg.add_attachment(content,maintype=maintype,subtype=subtype,filename=filename)
    if len(msg.as_bytes())>MAX: raise ValueError('message too large')
    return msg

def send_approved(message, host, port, username, password, allowed_recipients, approved=False, starttls=False):
    if approved is not True or address(str(message['To'])) not in allowed_recipients: raise PermissionError('explicit approval and recipient allowlist required')
    if message.get('Cc') or message.get('Bcc') or message.get('Resent-To') or message.get('Resent-Cc') or message.get('Resent-Bcc'): raise PermissionError('extra recipients prohibited')
    sender=address(str(message['From'])); recipient=address(str(message['To']))
    ctx=ssl.create_default_context()
    if starttls:
        with smtplib.SMTP(host,port,timeout=30) as client:
            client.ehlo(); client.starttls(context=ctx); client.ehlo()
            if username: client.login(username,password)
            return client.send_message(message,from_addr=sender,to_addrs=[recipient])
    with smtplib.SMTP_SSL(host,port,timeout=30,context=ctx) as client:
        if username: client.login(username,password)
        return client.send_message(message,from_addr=sender,to_addrs=[recipient])

def receive_uid(host,port,username,password,uid,mailbox='INBOX'):
    if not re.fullmatch(r'[1-9][0-9]{0,9}',str(uid)): raise ValueError('invalid UID')
    if mailbox!='INBOX': raise ValueError('only INBOX is supported')
    with imaplib.IMAP4_SSL(host,port,ssl_context=ssl.create_default_context(),timeout=30) as client:
        client.login(username,password)
        if client.select(mailbox,readonly=True)[0]!='OK': raise RuntimeError('mailbox unavailable')
        status,parts=client.uid('fetch',str(uid),f'(BODY.PEEK[]<0.{MAX+1}>)')
        if status!='OK': raise RuntimeError('fetch failed')
        raw=[p[1] for p in parts if isinstance(p,tuple)]
        if len(raw)!=1: raise ValueError('message unavailable')
        return parse_mime(raw[0])
