# Native mail service qualification

The service has a Noqeri entry point and compiled C11 providers. The C providers use established operating-system, OpenSSL, SQLite and libpq APIs. The optional authentication provider additionally uses libspf2 and OpenDKIM. No Python process is needed to run the executable; Python is used only by the loopback qualification harness and existing reference modules.

## Build and verify

Linux/POSIX development target. Install a C11 compiler, pkg-config, OpenSSL, SQLite and PostgreSQL client development headers. For authentication, install libspf2 and OpenDKIM development headers. With an SDK containing the Noqeri native mail ABI registry:

```sh
./scripts/qualify-native.sh noqeri sqlite
```

The script does not substitute a standalone C executable if the SDK is missing. A separate diagnostic path is `./scripts/qualify-native.sh standalone sqlite`. The test binds loopback only, creates a temporary certificate, tests TLS/authentication/relay denial, enqueues a signed MIME message, runs four workers, compares accepted bytes against persisted MIME and exercises crash recovery. It does not contact a live mail provider. Static build is optional with NOEMAILER_STATIC=1; archives and platform toolchain support are required.

## Native receive-only SMTP

```sh
./scripts/build-service.sh noqeri
build/noemailer inbound inbox.sqlite inbox@example.test 127.0.0.1 2525 cert.pem key.pem mx
```

The listener permits one configured local mailbox, null reverse path, SMTP DATA transparency, EHLO/HELO, STARTTLS, NOOP, RSET and QUIT. The submission profile requires STARTTLS and AUTH PLAIN with NOEMAILER_INBOUND_USER and NOEMAILER_INBOUND_PASSWORD (minimum 16 characters); it remains receive-only. Per-IP fixed windows allow 30 connections and 20 messages per minute; 128 active connections, 2 MiB message limit and durable SQLite inbox quotas. A successful response follows a committed inbox transaction. Bind to a trusted interface while qualifying; no public MX certification, SMTPUTF8, multiple recipient provisioning, comprehensive spam classification, DNS reputation, or relay delivery.

## Native PostgreSQL queue

Set NOEMAILER_QUEUE_BACKEND=postgresql and NOEMAILER_PG_DSN to a dedicated PostgreSQL DSN. TLS verify-full is enforced, including for loopback. A trusted administrator must provision the database and grant the required table privileges. The same enqueue/status/worker/recover commands select the native libpq queue. The DB argument is ignored in this mode; credentials are only supplied through the environment.

PostgreSQL uses binary MIME parameters, advisory transaction serialization for quota checks, row locking with SKIP LOCKED, a per-claim random fencing token, and server-clock retry scheduling. After an interrupted send, stop all workers on every host before explicitly recovering sending rows as uncertain. No automatic retry of an ambiguous SMTP acceptance.

Live integration is opt-in against an empty disposable TLS PostgreSQL database:

```sh
NOEMAILER_TEST_DISPOSABLE_DB=YES ./scripts/qualify-native.sh noqeri postgresql
```

## Experimental NoeSQL queue

The v0.9.6 engine has 512-row tables, bounded text parameters and a loopback-only PG protocol. Store metadata in NoeSQL and immutable, checksummed MIME blobs in a private local spool directory (0700); this is a hybrid backend, not a native BLOB engine. Maximum 256 retained payloads of 2 MiB each. The lock file serializes local claim and completion operations across threads/processes. All clients MUST share the same spool directory, access the same dedicated NoeSQL instance, and avoid modifying metadata directly. There is no multi-host coordination or production qualification. Payload is fsynced before metadata publication. An ambiguous metadata commit may leave an orphan spool file; do not delete it without offline reconciliation. Finished payloads are retained and there is no automated garbage collection.

Provision `native/noesql_schema.sql` using the NoeSQL CLI, start its loopback-only wire endpoint, and configure NOEMAILER_NOESQL_PORT, NOEMAILER_NOESQL_USER, NOEMAILER_NOESQL_DB, and NOEMAILER_NOESQL_PASSWORD in the process environment. Set NOEMAILER_QUEUE_BACKEND=noesql and NOEMAILER_NOESQL_EXPERIMENTAL=1, passing the spool directory as the DB argument. The opt-in test requires empty dedicated metadata and starts a temporary spool directory:

```sh
NOEMAILER_TEST_DISPOSABLE_DB=YES ./scripts/qualify-native.sh noqeri noesql
```

## Native mail authentication

```sh
NOEMAILER_MAIL_AUTH=1 ./scripts/build-service.sh noqeri
NOEMAILER_CHECK_AUTH=1 build/noemailer inbound inbox.sqlite inbox@example.test 127.0.0.1 2525 cert.pem key.pem mx
```

libspf2 evaluates the actual SMTP peer and envelope identity; OpenDKIM verifies signatures and body hashes, filters weak RSA signatures and partially signed bodies. The DMARC code walks DNS with an eight-query limit per domain using the RFC 9989 discovery design (https://www.rfc-editor.org/rfc/rfc9989.html), handles strict and relaxed alignment and records advisory results in the inbox. It does not enforce a reject/quarantine policy. From parsing is a restricted mailbox profile, invalid/ambiguous headers are indeterminate, policy parsing requires explicit p, subdomain/nonexistent-domain effective policy, reporting and complete RFC conformance remain unqualified. Missing provider dependencies cause an explicit build error when enabled; requesting checks in a build without the provider fails at startup.

## Verification record

At the time of this change, the exact committed native/dmarc.c and native/dmarc.h built with GCC -std=c11 -O2 -Wall -Wextra -Werror and passed the offline parser/tree-walk fixture. The exact native/pg_queue.c compiled as an object with the installed libpq/OpenSSL headers. These results do not establish successful PostgreSQL queries. A Noqeri SDK, live PostgreSQL/NoeSQL server, libspf2/OpenDKIM headers and a full checkout were unavailable locally. The full executable suite is committed but must be executed on a machine with those dependencies. No new end-to-end throughput or memory numbers are claimed.

### Additional locally executed component checks

The exact native/inbound.c source (Git blob 256ffd6e1f56d038e9957e1230848a06316ddda3) compiled with GCC -Werror and passed a loopback STARTTLS fixture with an isolated auth-disabled mail-auth stub, password authentication enabled at SMTP level, failed authentication and relay denial, eight concurrent clients, exact persisted bytes, and a 20-message/60-second per-IP limit (21st rejected). The exact native/noesql_queue.c (blob 5ec4f116dffa385be48f48743ddbd434bb697187) compiled with GCC -Werror. Its private spool fixture passed exclusive creation, byte-exact reload and checksum rejection after tampering. This does not test NoeSQL wire compatibility. Reproduce these component checks using ./scripts/qualify-components.sh. Full Noqeri execution and live SQL engine checks remain blocked.
