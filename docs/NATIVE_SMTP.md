# Native SMTP implementation (Linux/POSIX)
 
The native C/OpenSSL/SQLite package is separate from the optional Python reference
runtime. No Python or Node.js is needed to build or operate the SMTP executable.
The Noqeri-facing typed package ABI uses the compiler change in Noqeri PR #156.
The existing Noqeri SMTP source remains available; the executable's wire engine
is C, not a pure Noqeri implementation.

Install a C11 toolchain, pkg-config, OpenSSL development libraries and SQLite
development libraries. Build:
 
    sh scripts/build-native-smtp.sh
    build/noemailer-smtp send smtp.example.test 587 starttls a@example.test b@example.test message.eml

Set NOEMAILER_SMTP_USER and NOEMAILER_SMTP_PASSWORD only when needed; AUTH PLAIN
requires verified TLS and server advertisement. The message file is already
composed 7-bit MIME with CRLF and a blank header/body separator, not dot-stuffed.
Use one envelope recipient per call. Supports implicit TLS and mandatory
STARTTLS, certificate/hostname verification, EHLO, AUTH PLAIN, envelope,
DATA dot transparency and reply parsing. Result 250 means accepted by upstream,
not final delivery. -3 means uncertain and must not be automatically retried.

Inbound: use a private directory for the database and TLS key and a certificate
trusted by your test client. The listener binds only to IPv4 loopback, requires
TLS before the envelope, rejects all recipients except the configured address,
and stores data transactionally before sending 250. It supports eight bounded
concurrent sessions; each connection has bounded command/body size and timeout.
It is not a public MX or authenticated relay.

    build/noemailer-smtp serve 2525 b@example.test inbox.db cert.pem key.pem starttls

Native test (Python is a test-only harness):
 
    python3 test/test_native_smtp.py

Compiler integration (compiler from Noqeri PR #156, not the unmodified SDK):

    sh scripts/test-native-smtp-abi.sh

The fixture checks scalar external calls and void external codegen through the
actual object linker. Raw-pointer submission and the pre-existing high-level
Noqeri slice-based transport still need compiled end-to-end qualification.
The native build emits a conventional dynamically linked executable and a
static package archive, not a verified fully static Loom single binary.
Missing: public MX routing, SMTPUTF8, AUTH LOGIN/XOAUTH2, inbound AUTH, SPF/DMARC,
native pooled delivery workers, durable outbound queue integration, multi-recipient
submission API, graceful server shutdown, and production benchmarks.
