# SPDX-License-Identifier: MIT OR Apache-2.0
"""Explicit, synchronous SMTP submission. No network activity until called."""
from dataclasses import dataclass, field
from email.message import EmailMessage
from email import policy
from email.headerregistry import Address
from email.utils import formatdate, make_msgid
from contextlib import contextmanager
import re
import smtplib
import ssl
import threading

MAX_MESSAGE = 25 * 1024 * 1024
MAX_RECIPIENTS = 100
_LOCAL = re.compile(r"[A-Za-z0-9!#$%&'*+/=?^_`{|}~.-]+", re.ASCII)
_LABEL = re.compile(r"[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?", re.ASCII)

def clean(value):
    if not isinstance(value, str) or any(ord(c) < 32 or ord(c) == 127 for c in value):
        raise ValueError("invalid header or SMTP parameter")
    return value

def mailbox(value):
    clean(value)
    if value.count("@") != 1:
        raise ValueError("expected bare mailbox")
    local, domain = value.rsplit("@", 1)
    if not _LOCAL.fullmatch(local) or len(local) > 64 or local.startswith(".") or local.endswith(".") or ".." in local:
        raise ValueError("invalid mailbox local part")
    domain = domain.encode("idna").decode("ascii").lower()
    if not all(_LABEL.fullmatch(label) for label in domain.split(".")) or "." not in domain:
        raise ValueError("invalid mailbox domain")
    result = local + "@" + domain
    if len(result) > 254:
        raise ValueError("mailbox too long")
    return result

def recipients(values):
    if isinstance(values, str):
        values = (values,)
    result = []
    for value in values:
        if len(result) >= MAX_RECIPIENTS:
            raise ValueError("too many recipients")
        result.append(mailbox(value))
    return tuple(dict.fromkeys(result))

@dataclass(frozen=True)
class Attachment:
    filename: str
    content: bytes = field(repr=False)
    content_type: str = "application/octet-stream"
    cid: str = ""

@dataclass(frozen=True)
class Message:
    sender: str
    recipients: tuple
    message_id: str
    data: bytes = field(repr=False)

def compose(sender, to=(), *, subject="", text="", html=None, cc=(), bcc=(),
            reply_to=None, attachments=(), headers=None):
    sender = mailbox(sender)
    to, cc, bcc = recipients(to), recipients(cc), recipients(bcc)
    envelope = recipients(to + cc + bcc)
    if not envelope:
        raise ValueError("at least one recipient required")
    msg = EmailMessage(policy=policy.SMTP.clone(cte_type="7bit"))
    msg["From"] = Address(addr_spec=sender)
    if to:
        msg["To"] = tuple(Address(addr_spec=x) for x in to)
    if cc:
        msg["Cc"] = tuple(Address(addr_spec=x) for x in cc)
    if reply_to:
        msg["Reply-To"] = Address(addr_spec=mailbox(reply_to))
    msg["Subject"] = clean(subject)
    msg["Date"] = formatdate(localtime=False)
    msg["Message-ID"] = make_msgid(domain=sender.rsplit("@", 1)[1])
    for name, value in (headers or {}).items():
        if not re.fullmatch(r"X-[A-Za-z0-9-]+", name, re.IGNORECASE):
            raise ValueError("only X- custom headers supported")
        msg[name] = clean(value)
    if not isinstance(text, str) or (html is not None and not isinstance(html, str)):
        raise ValueError("text and HTML must be strings")
    total = len(text.encode("utf-8")) + (len(html.encode("utf-8")) if html is not None else 0)
    if total > MAX_MESSAGE:
        raise ValueError("message too large")
    msg.set_content(text, cte="quoted-printable")
    if html is not None:
        msg.add_alternative(html, subtype="html", cte="quoted-printable")
    regular = []
    for i, part in enumerate(attachments):
        if i >= 100 or not isinstance(part, Attachment) or not isinstance(part.content, bytes):
            raise ValueError("invalid or excessive attachments")
        total += len(part.content)
        if total > MAX_MESSAGE:
            raise ValueError("message too large")
        clean(part.filename)
        if not re.fullmatch(r"[A-Za-z0-9!#$&^_.+-]+/[A-Za-z0-9!#$&^_.+-]+", part.content_type):
            raise ValueError("invalid MIME type")
        main, sub = part.content_type.split("/")
        if main.lower() in ("multipart", "message"):
            raise ValueError("nested attachment MIME type not supported")
        if part.cid:
            if html is None or not re.fullmatch(r"[A-Za-z0-9_.@+-]+", part.cid):
                raise ValueError("invalid inline content ID")
            msg.get_payload()[-1].add_related(part.content, maintype=main, subtype=sub,
                cid="<" + part.cid + ">", filename=part.filename, disposition="inline")
        else:
            regular.append((part, main, sub))
    for part, main, sub in regular:
        msg.add_attachment(part.content, maintype=main, subtype=sub, filename=part.filename)
    data = msg.as_bytes()
    if len(data) > MAX_MESSAGE:
        raise ValueError("encoded message too large")
    if any(len(line) > 998 for line in data.split(b"\r\n")):
        raise ValueError("message line too long")
    return Message(sender, envelope, str(msg["Message-ID"]), data)

@dataclass(frozen=True)
class SMTPConfig:
    host: str
    port: int = 587
    mode: str = "starttls"
    username: str = field(default="", repr=False)
    password: str = field(default="", repr=False)
    access_token: str = field(default="", repr=False)
    timeout: float = 30
    ca_file: str = ""
    def __post_init__(self):
        clean(self.host)
        if not self.host or not 1 <= self.port <= 65535 or not 0 < self.timeout <= 300:
            raise ValueError("invalid SMTP endpoint")
        if self.mode not in ("starttls", "implicit"):
            raise ValueError("verified TLS required")
        if bool(self.username) != bool(self.password or self.access_token) or (self.password and self.access_token):
            raise ValueError("invalid authentication configuration")
        for value in (self.username, self.password, self.access_token):
            clean(value)

@dataclass(frozen=True)
class RecipientReply:
    address: str
    code: int
    response: bytes = field(repr=False)
    @property
    def retryable(self):
        return 400 <= self.code < 500

@dataclass(frozen=True)
class Delivery:
    message_id: str
    accepted: tuple
    rejected: tuple
    code: int
    response: bytes = field(repr=False)

class DeliveryError(Exception):
    def __init__(self, phase, code=None, *, uncertain=False, rejected=()):
        self.phase, self.code, self.uncertain, self.rejected = phase, code, uncertain, rejected
        super().__init__(f"SMTP {phase} failed (code={code}, uncertain={uncertain})")
    @property
    def retryable(self):
        return not self.uncertain and self.code is not None and 400 <= self.code < 500

class SMTPTransport:
    def __init__(self, config):
        self.config = config

    def connect(self):
        c = self.config
        ctx = ssl.create_default_context(cafile=c.ca_file or None)
        ctx.minimum_version = ssl.TLSVersion.TLSv1_2
        client = None
        try:
            if c.mode == "implicit":
                client = smtplib.SMTP_SSL(c.host, c.port, timeout=c.timeout, context=ctx)
            else:
                client = smtplib.SMTP(c.host, c.port, timeout=c.timeout)
            code, _ = client.ehlo()
            if code != 250:
                raise DeliveryError("EHLO", code)
            if c.mode == "starttls":
                if not client.has_extn("starttls"):
                    raise DeliveryError("STARTTLS required")
                client.starttls(context=ctx)
                code, _ = client.ehlo()
                if code != 250:
                    raise DeliveryError("EHLO after STARTTLS", code)
            if c.access_token:
                if "XOAUTH2" not in client.esmtp_features.get("auth", "").upper().split():
                    raise DeliveryError("XOAUTH2 unavailable")
                def auth(challenge=None):
                    return f"user={c.username}\x01auth=Bearer {c.access_token}\x01\x01" if challenge is None else ""
                client.auth("XOAUTH2", auth)
            elif c.username:
                client.login(c.username, c.password)
            return client
        except (OSError, smtplib.SMTPException) as exc:
            if client is not None:
                client.close()
            if isinstance(exc, ssl.SSLCertVerificationError):
                raise DeliveryError("certificate verification", 535) from exc
            if isinstance(exc, smtplib.SMTPResponseException):
                raise DeliveryError("connect", exc.smtp_code) from exc
            raise DeliveryError("connect", 451) from exc
        except BaseException:
            if client is not None:
                client.close()
            raise

    def verify(self):
        client = self.connect()
        try:
            code, _ = client.noop()
            if code != 250:
                raise DeliveryError("NOOP", code)
            return True
        finally:
            client.close()

    def _deliver(self, client, message):
        if not isinstance(message, Message):
            raise TypeError("expected composed Message")
        sender = mailbox(message.sender)
        targets = recipients(message.recipients)
        if not targets or not isinstance(message.data, bytes) or len(message.data) > MAX_MESSAGE:
            raise ValueError("invalid message")
        if not message.data.isascii() or b"\x00" in message.data:
            raise ValueError("only 7-bit MIME is supported")
        if re.search(rb"(?<!\r)\n|\r(?!\n)", message.data) or any(len(line)>998 for line in message.data.split(b"\r\n")):
            raise ValueError("invalid SMTP wire format")
        options = []
        if client.has_extn("size"):
            advertised = client.esmtp_features.get("size", "").split()
            if advertised and advertised[0].isdigit() and int(advertised[0]) and len(message.data) > int(advertised[0]):
                raise DeliveryError("SIZE", 552)
            options.append("SIZE=" + str(len(message.data)))
        phase = "MAIL FROM"
        rejected, accepted = [], []
        try:
            code, response = client.mail(sender, options)
            if code != 250:
                raise DeliveryError(phase, code)
            phase = "RCPT TO"
            for recipient in targets:
                code, response = client.rcpt(recipient)
                reply = RecipientReply(recipient, code, response)
                if code in (250, 251, 252):
                    accepted.append(reply)
                else:
                    rejected.append(reply)
                    if code == 421:
                        raise DeliveryError(phase, code, rejected=tuple(rejected))
            if not accepted:
                raise DeliveryError("all recipients rejected", rejected=tuple(rejected))
            phase = "DATA"
            code, response = client.data(message.data)
            if code != 250:
                raise DeliveryError(phase, code, rejected=tuple(rejected))
            return Delivery(message.message_id, tuple(accepted), tuple(rejected), code, response)
        except smtplib.SMTPResponseException as exc:
            raise DeliveryError(phase, exc.smtp_code, rejected=tuple(rejected)) from exc
        except (OSError, smtplib.SMTPException) as exc:
            # The server may have accepted the message before the connection failed.
            raise DeliveryError(phase, uncertain=phase == "DATA", rejected=tuple(rejected)) from exc

    def send(self, message):
        client = self.connect()
        try:
            return self._deliver(client, message)
        finally:
            client.close()

class SMTPPool(SMTPTransport):
    """Bounded thread-safe reuse; failures discard connections, never auto-retry."""
    def __init__(self, config, max_connections=4, max_messages=50):
        super().__init__(config)
        if not 1 <= max_connections <= 64 or not 1 <= max_messages <= 1000:
            raise ValueError("invalid pool limits")
        self._slots = threading.BoundedSemaphore(max_connections)
        self._lock = threading.Lock()
        self._idle = []
        self._closed = False
        self._max_messages = max_messages

    def send(self, message):
        if not self._slots.acquire(timeout=self.config.timeout):
            raise TimeoutError("SMTP pool exhausted")
        client, count, reusable = None, 0, False
        try:
            with self._lock:
                if self._closed:
                    raise RuntimeError("SMTP pool closed")
                if self._idle:
                    client, count = self._idle.pop()
            if client is not None:
                try:
                    code, _ = client.noop()
                    if code != 250:
                        raise OSError("stale connection")
                except (OSError, smtplib.SMTPException):
                    client.close()
                    client, count = None, 0
            if client is None:
                client = self.connect()
            result = self._deliver(client, message)
            count += 1
            reusable = count < self._max_messages
            return result
        finally:
            try:
                if client is not None:
                    with self._lock:
                        if reusable and not self._closed:
                            self._idle.append((client, count))
                        else:
                            client.close()
            finally:
                self._slots.release()

    def close(self):
        with self._lock:
            self._closed = True
            idle, self._idle = self._idle, []
        for client, _ in idle:
            client.close()

    def __enter__(self):
        return self
    def __exit__(self, *args):
        self.close()
