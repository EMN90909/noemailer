# NoeMailer mail service reference runtime

The service implementation is Python 3.10+ and is optional. The Noqeri native source now includes relaxed DKIM body canonicalization and queue retry policy, but does not yet link a network/crypto/storage provider for these services. Noqeri-native delivery remains unqualified.

## Setup

Install the optional signer with `python3 -m pip install -r requirements-mail.txt`. No other dependency is required for the queue, SMTP sink or developer MCP tools. Use a private, local filesystem directory for databases, WAL files and private keys; do not put them in Git.

## Inbound SMTP

```sh
python3 runtime/mail_service.py inbound --db inbox.sqlite \
  --recipient inbox@example.com --port 2525 --connections 128
```

The default loopback listener accepts only explicitly configured recipient mailboxes and never relays. It implements EHLO/HELO, SIZE, MAIL FROM (including null reverse path), RCPT TO, DATA, RSET, NOOP and QUIT. DATA is dot-unstuffed and stored transactionally before the success response. Public listeners require implicit TLS (`--cert` and `--key`); it is not a public port-25 MX replacement. Inbound STARTTLS, AUTH, SMTPUTF8, 8BITMIME, DSN, anti-spam policy, DKIM verification, MX handling and per-IP admission control are not implemented. Avoid direct public exposure until those policies and load qualification are added.

The async listener has a default 128 active SMTP sessions, configurable up to 1024, subject to a 512 MiB aggregate configured message budget. SQLite writes run off the event loop. The underlying TLS handshake and OS backlog also require external connection/rate controls. These are configuration limits, not measured throughput.

## DKIM and outbound delivery

Generate a dedicated RSA 2048-bit key using a trusted cryptographic utility; publish its public key at selector._domainkey.example.com as a DKIM TXT record. Keep the private key outside the repository. The signer uses dkimpy RSA-SHA256 relaxed/relaxed, signs common author and MIME headers, and rejects a mismatched From domain. It does not publish DNS or verify DNS propagation.

```sh
export NOEMAILER_DKIM_KEY_FILE=/secure/dkim.pem
export NOEMAILER_DKIM_DOMAIN=example.com
export NOEMAILER_DKIM_SELECTOR=mail
python3 runtime/mail_service.py enqueue --db queue.sqlite \
  --sender sender@example.com --to recipient@example.net \
  --subject Hello --text 'Hello from NoeMailer'
python3 runtime/mail_service.py worker --db queue.sqlite \
  --host smtp.example.com --port 587 --workers 8
python3 runtime/mail_service.py status --db queue.sqlite
```

Supply SMTP_USER and SMTP_PASSWORD (or SMTP_ACCESS_TOKEN) via the trusted process environment, never command line or source code. Use verified STARTTLS or implicit TLS. Queue jobs are per recipient, with one shared immutable MIME blob per message; sign before enqueueing. SQLite WAL and synchronous FULL protect committed state. Claim transactions prevent concurrent workers from selecting the same job. The worker supports 1–64 threads and a matching bounded SMTP connection pool. On explicit temporary failures the queue delays 15 seconds, 30 seconds, etc. up to an hour, for eight attempts by default. Permanent failures become dead; uncertain deliveries require operator reconciliation. A successful SMTP result means accepted by the relay, not necessarily delivered to the inbox.

After a crash, stop every worker against that database before invoking DeliveryQueue.recover_stopped_workers(); this marks interrupted claims uncertain, not pending. Inspect provider records and use resolve_uncertain(jid, delivered=...) only after reconciliation. False marks the old job dead; any resend requires an explicit new enqueue. Purge old sent/dead jobs with purge_completed(before_epoch). Capacity limits include retained jobs and message bytes; database/WAL overhead is additional. Do not use SQLite on shared network filesystems or claim exactly-once delivery. Multiple processes on a single local filesystem can atomically claim jobs, but there is no distributed queue coordinator.

## MCP

Run `python3 runtime/noemailer_ai.py` over stdio. Optional NOEMAILER_QUEUE_PATH is a trusted, preconfigured local queue path. Existing AI analysis tools remain; four tools operate without an AI provider:

- validate_mailbox — normalize and validate bare addresses.
- preview_message — generate a bounded MIME preview without sending.
- queue_status — read-only aggregate state counts.
- mail_capabilities — feature and limitation discovery.

By default MCP cannot enqueue, send, read inbox contents, alter queue state, read private keys, or accept arbitrary paths. The opt-in [agent workflow](AGENT_WORKFLOW.md) can enqueue an immutable operator-approved draft using the reference SQLite queue. No inbound email is passed to AI automatically. Authenticated Streamable HTTP is available via runtime/mcp_http.py; native MCP execution remains outstanding.

## Testing

```sh
python3 -m unittest discover -s test -p 'test_*.py' -v
./scripts/test.sh
```

Tests cover concurrent claims, queue reopening, uncertain outcomes, local SMTP sessions, DKIM verification/tampering with a disposable key, and MCP restrictions. DKIM tests skip if dkimpy or openssl is missing. These tests are committed, not evidence of execution in the current development environment.
