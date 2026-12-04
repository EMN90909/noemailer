
# Native components and distributed delivery preview

The native C providers are Python-free OS/cryptographic/database adapters; Noqeri remains the application-facing source language. Linux x86-64 GCC/OpenSSL/SQLite component tests were run locally. The SDK was not available and the portable backend has not registered the new externs, so the full Noqeri executable is not qualified. No binary release is claimed.

## Native build

```sh
./scripts/build-native-components.sh
build/noemailer-dkim example.com mail /private/key.pem < message.eml > signed.eml
```

Requires a C compiler, pkg-config, OpenSSL development libraries and SQLite development libraries. DKIM uses RSA-SHA256 PKCS#1 v1.5 and simple/simple canonicalization. Input must be finalized ASCII CRLF MIME with a bare matching From, no duplicate signed headers and no Bcc. Use a dedicated 2048–4096 bit RSA key. Python is not required for signing. Noqeri's relaxed-body canonicalizer remains separate. The Noqeri pointer/length ABI wraps the native signer, TCP/TLS adapter and SQLite queue; these wrappers still require compiler linking and independent execution. The queue uses a separate native_mail_jobs table, not the reference queue schema. Use one connection per worker and a private local directory. The native TLS adapter verifies system trust and hostname/IP, enforces TLS 1.2+, uses socket/handshake deadlines after DNS resolution, and supports a TCP upgrade. DNS resolution may block; Linux SIGPIPE handling must be configured by the trusted embedding process. Native inbound networking is not implemented by this client adapter.

## Distributed queue

The existing SQLite queue remains the default. Set NOEMAILER_PG_DSN to a dedicated PostgreSQL connection string with verified TLS (sslmode=verify-full for remote deployments); never expose credentials in source. Install requirements-mail.txt and use:

```sh
python3 runtime/mail_service.py worker --backend postgresql --db ignored --host smtp.example.com --workers 16
```

PostgreSQL claim uses FOR UPDATE SKIP LOCKED, token-fenced completions and advisory transaction lock for enqueue quotas. Multiple hosts can share a queue; synchronize worker clocks. Recovery still requires stopping ALL workers before quarantining interrupted sends. NoeSQL selection fails closed because its current v0.9.6 loopback wire protocol, capacity, BLOB and locking guarantees do not qualify it for distributed mail. No PostgreSQL instance or NoeSQL SDK was available for local integration testing.

## STARTTLS inbound

```sh
python3 runtime/mx_server.py --db inbox.sqlite --recipient local@example.com --host 127.0.0.1 --port 2525 --cert cert.pem --key key.pem --check-auth
```

Explicit recipient allowlist, opportunistic STARTTLS for MX, TLS-required AUTH for --submission, per-IP connection and DATA limits, bounded message size and concurrency. Submission requires configured NOEMAILER_INBOUND_USER and NOEMAILER_INBOUND_PASSWORD (16+ characters); it remains receive-only and cannot relay. SPF and inbound DKIM checks use optional standard libraries. DMARC is exact alignment only, no organizational-domain or relaxed-alignment policy discovery; results are advisory except conclusive strict reject. No comprehensive spam filter or public port-25 production qualification. Configure MX DNS, certificate, firewall, external rate limits and abuse controls independently. Never execute inbound content.

## Remote MCP

```sh
# Configure a random 32+ character NOEMAILER_MCP_TOKEN in the environment.
python3 runtime/mcp_http.py --host 127.0.0.1 --port 8765
```

For remote bind configure certificate and key. Set allowed browser Origins via NOEMAILER_MCP_ORIGINS. Bearer-authenticated JSON-only Streamable HTTP 2025-11-25 profile with bounded sessions, no optional SSE stream, no OAuth discovery and no send/queue mutations. Use a trusted TLS reverse proxy and rate limits before external exposure.

## Measured component microbenchmarks

Linux x86-64, GCC 14.2.0 -O2, OpenSSL 3.5.5, SQLite 3.46.1. Single local run, no external network. DKIM 100 fresh processes with 66-byte message and 2048-bit key: 215.18 signatures/s, 4.47 ms median, 5.80 ms p95, mean 4.65 ms, 4096 KiB peak RSS for one separately measured CLI process. OpenSSL independently verified the generated signature and body digest.

Native SQLite ABI, 1000 roughly 1 KiB jobs, WAL synchronous FULL, one enqueue thread: 1944.05 jobs/s, 0.398 ms median and 0.906 ms p95. Eight threads, claim+finish: 1194.82 jobs/s, 0.645 ms median and 1.218 ms p95; 1000 unique completed IDs, no duplicates. Python ctypes measurement harness peak RSS 107020 KiB, not native-only RSS. Local native TCP/STARTTLS fixture passed matching hostname verification and rejected a certificate mismatch. No SMTP throughput, real PostgreSQL throughput, distributed fault injection, full Noqeri execution or cross-platform certification was measured.

Reproduce after native build with python3 benchmarks/dkim.py and python3 benchmarks/native_queue.py. The benchmark harness uses Python; the libraries do not.
