# SMTP submission API (reference runtime)

This is the existing optional Python runtime, not a replacement for Noqeri. The native transport still needs an SDK TLS ABI provider. No live messages are sent by tests.

```python
import os
from smtp_transport import SMTPConfig, SMTPPool, compose, Attachment

config = SMTPConfig("smtp.example.com", port=587,
    username=os.environ["SMTP_USER"], password=os.environ["SMTP_PASSWORD"])
message = compose("sender@example.com", ["recipient@example.com"],
    subject="Hello", text="Plain text", html="<p>Hello</p>",
    attachments=[Attachment("report.txt", b"report", "text/plain")])
with SMTPPool(config, max_connections=4) as mailer:
    result = mailer.send(message)
    print(result.code, [r.address for r in result.accepted])
```

Set PYTHONPATH=runtime when running from the repository. Use mode="implicit" and port=465 for implicit TLS. STARTTLS is mandatory in the default mode; certificate and hostname verification are enabled. Supply an existing access_token instead of password for XOAUTH2 (token acquisition/refresh is caller-owned). Password authentication delegates to the standard SMTP SASL implementations.

To/Cc/Bcc are separate from the envelope; Bcc is never serialized. The composer supports plain text, HTML, inline CID images, byte attachments and X-headers, with seven-bit transfer encodings. The conservative mailbox parser supports IDNA domain conversion but not SMTPUTF8 local parts. Messages and recipients are bounded. Files/URLs are not fetched automatically. The pool reuses successful sessions and discards failed ones. Delivery.accepted denotes SMTP server acceptance, not final inbox delivery; rejected contains per-recipient status. Never resend accepted recipients after a partial delivery. DeliveryError.uncertain means the message may already have been accepted; reconcile before retrying. Explicit 4xx responses can be retried by caller policy. No durable queue or automatic retry is included.

The separate agent-facing send_approved function remains unchanged and retains its approval and allowlist checks. Do not expose the unrestricted transport directly to untrusted models or inbound email.

Run: python3 -m unittest discover -s test -p 'test_smtp_transport.py' -v

Native changes: quoted-printable transfer encoding, preflight serialization and RCPT 251/252 handling; SDK compilation and actual TLS delivery remain unqualified. Missing features include native TLS/STARTTLS, native MIME multipart, SMTPUTF8, DKIM, inbound SMTP/LMTP, DSN, persistent queues and provider interoperability testing.
