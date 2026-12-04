# SPDX-License-Identifier: MIT OR Apache-2.0
"""DKIM signing via dkimpy (RFC 6376); never accepts keys from message content."""
from dataclasses import replace
from pathlib import Path
import re
if __package__:
    from .smtp_transport import Message, MAX_MESSAGE, mailbox
else:
    from smtp_transport import Message, MAX_MESSAGE, mailbox

def sign(message, domain, selector, private_key):
    import dkim
    if not isinstance(message, Message):
        raise TypeError("expected Message")
    domain = mailbox("dkim@" + domain).split("@", 1)[1]
    if not re.fullmatch(r"[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?", selector):
        raise ValueError("invalid selector")
    if not isinstance(private_key, bytes) or len(private_key) > 65536:
        raise ValueError("invalid private key")
    if not message.data.isascii() or len(message.data) > MAX_MESSAGE:
        raise ValueError("invalid wire message")
    if re.search(rb"(?<!\r)\n|\r(?!\n)", message.data):
        raise ValueError("message must use CRLF")
    # Restrict signing to a matching From domain; no untrusted From identities.
    from email import policy
    from email.parser import BytesParser
    parsed = BytesParser(policy=policy.default).parsebytes(message.data, headersonly=True)
    addresses = parsed["From"].addresses if parsed["From"] else ()
    if len(parsed.get_all("From", [])) != 1 or len(addresses) != 1:
        raise ValueError("single From required")
    if mailbox(addresses[0].addr_spec).rsplit("@", 1)[1] != domain:
        raise ValueError("From domain does not match signing domain")
    if parsed.get("DKIM-Signature") is not None:
        raise ValueError("already signed")
    # dkimpy provides canonicalization, header folding, and RSA SHA-256.
    wanted = (b"from", b"to", b"cc", b"subject", b"date", b"message-id",
              b"mime-version", b"content-type", b"content-transfer-encoding", b"reply-to")
    present = [h for h in wanted if parsed.get(h.decode()) is not None]
    header = dkim.sign(message.data, selector.encode("ascii"), domain.encode("ascii"),
                       private_key, canonicalize=(b"relaxed", b"relaxed"),
                       signature_algorithm=b"rsa-sha256", include_headers=present,
                       linesep=b"\r\n")
    result = header + message.data
    if len(result) > MAX_MESSAGE:
        raise ValueError("signed message too large")
    return replace(message, data=result)

def sign_file(message, domain, selector, key_path):
    # Path supplied only by a trusted application or operator.
    with Path(key_path).open("rb") as f:
        key = f.read(65537)
    return sign(message, domain, selector, key)
