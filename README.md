# NoeMailer

**A product of NoeLabs by Noethric.**

**NoeMailer is a native Noqeri mail engine with an optional AI/MCP reference runtime.** Its `src/` tree follows the subsystem layout of [Nodemailer](https://github.com/nodemailer/nodemailer), translated to `.noqeri` source files and expanded with Noqeri-native project conventions. The native core is not a Node.js wrapper and does not embed a JavaScript mailer. The optional Python runtime is separate and is not linked into the native binary.

## Source layout

```text
src/
├── errors.noqeri
├── nodemailer.noqeri
├── base64/index.noqeri
├── dkim/{index,message-parser,relaxed-body,sign}.noqeri
├── fetch/{cookies,index}.noqeri
├── json-transport/index.noqeri
├── mail-composer/index.noqeri
├── mailer/{index,mail-message}.noqeri
├── mime-funcs/index.noqeri
├── mime-node/{last-newline,le-unix,le-windows}.noqeri
├── punycode/index.noqeri
├── qp/index.noqeri
├── sendmail-transport/index.noqeri
├── ses-transport/index.noqeri
├── shared/{index,objects,url}.noqeri
├── smtp-connection/{data-stream,http-proxy-client,server-message-id}.noqeri
├── smtp-pool/{index,pool-resource}.noqeri
├── smtp-transport/index.noqeri
├── stream-transport/index.noqeri
├── well-known/index.noqeri
├── well-known/services.nqon
└── xoauth2/index.noqeri
```

`services.nqon` is the Noqeri Object Notation conversion of Nodemailer's provider-service dataset. `project.nqon` is the canonical project manifest, and `src/nodemailer.noqeri` is the executable/library entry point. `test/` and `examples/` use Noqeri source as well.

## Implemented today

- `src/mailer/index.noqeri`: conservative ASCII mailbox validation, header-injection rejection and bounded body validation.
- `src/base64/index.noqeri`: Base64 encoding used by SMTP AUTH PLAIN and the tests.
- `src/mime-funcs/index.noqeri`: bounded plain-text MIME serialization with quoted-printable encoding, CRLF normalization and SMTP dot transparency.
- `src/smtp-transport/index.noqeri`: SMTP transaction source for implicit TLS, EHLO, optional AUTH PLAIN, MAIL FROM, RCPT TO, DATA and QUIT.
- `src/stream-transport/index.noqeri`: Nodemailer-compatible readable-stream and buffered-message transport module. Its Node.js stream, MIME, logger and callback operations are explicitly declared host ABI functions.
- `test/mailer/validation.noqeri` and `test/mime-node/mime.noqeri`: executable validation and MIME/Base64 behavior tests.
- The remaining mirrored files establish source-module boundaries. Their presence and successful type-checking do **not** imply that their feature implementations are complete; the structural smoke tests are not substitutes for behavioral tests.

## SMTP submission reference transport

The optional runtime now includes `runtime/smtp_transport.py`: verified TLS, SMTP password and XOAUTH2 authentication, multipart text/HTML, attachments, inline CID images, To/Cc/Bcc envelopes, per-recipient results, SIZE checks and bounded connection pooling. See [SMTP API](docs/SMTP.md). This is not the native TLS implementation; it does not establish production qualification. The agent approval path remains separate.

## Loom single-binary build (Linux/ELF preview)

With Noqeri 0.1.5.5-compatible SDK, a GCC-compatible toolchain, pkg-config and static OpenSSL/SQLite development archives:

```sh
./scripts/build-service.sh loom
./scripts/qualify-loom.sh
```

Loom links the Noqeri-generated service entry and native providers into one ELF executable, with GCC cross-object LTO and section garbage collection. The default Loom profile includes SQLite, TLS, DKIM signing and inbound/outbound SMTP; optional PostgreSQL and experimental NoeSQL require `NOEMAILER_PROFILE=full` plus their static archives. Unsupported backends fail explicitly in the SQLite-only profile. Set `NOEMAILER_NATIVE_CPU=1` for a host-specific build (not portable to older CPUs). Runtime data, credentials, certificates and trust roots remain external. No ELF interpreter or DT_NEEDED is not proof that glibc NSS or OpenSSL provider modules never dynamically load; qualify DNS and TLS on the deployment target. A fully static build is not automatically smaller than a dynamically linked file. Noqeri Leash checks pure MIME source with `--safe`; C providers are outside its proof boundary. The static build rejects ELF shared-library dependencies rather than silently falling back. Static linking may increase executable file size relative to dynamic linking; it removes separate shared-library deployment requirements, not necessarily RSS.

This path is committed for qualification; it is not yet a measured Loom performance result. The explicit `noqeri` and `standalone` builds remain available for compatibility/diagnostics.

## Native mail service preview

The Python-free service build uses a Noqeri entry point and native C11 providers for outbound SMTP, DKIM signing, local-recipient inbound STARTTLS/AUTH, SQLite and libpq PostgreSQL queues. An opt-in NoeSQL metadata/spool adapter and optional SPF/DKIM verification plus DMARC discovery are available. See [native qualification and backend setup](docs/NATIVE_QUALIFICATION.md). Run `./scripts/build-service.sh noqeri` with a compatible compiler or `./scripts/qualify-components.sh` for isolated component tests. Full Noqeri executable qualification, live PostgreSQL/NoeSQL integration, authentication provider builds and public MX certification are pending.

### Native hot-path improvements

The native SQLite queue maintains transactional retained-row and MIME-byte counters instead of scanning every retained message on enqueue. Existing queues are initialized atomically on first open; keep the database backed up before upgrading. SMTP receive and reply parsing use bounded 4 KiB read buffers, with a fail-closed STARTTLS boundary, and native outbound DATA uses a bounded 16 KiB write buffer. No new runtime dependencies are introduced. The existing SMTP acceptance/uncertain-delivery rules and durable WAL settings are unchanged. These source changes require native qualification and controlled before/after benchmarks before claiming measured throughput improvements.

## Mail service and concurrency

The optional reference runtime also provides RSA-SHA256 DKIM signing, an async local-recipient SMTP sink, SQLite WAL delivery queues with per-recipient jobs, bounded worker pools and a service CLI. See [mail service setup](docs/MAIL_SERVICE.md). The reference service remains available for compatibility; see the native service preview above. The service is not production-qualified.

## Run NoeMailer from Python, Docker or Noqeri

Install the reference runtime from this checkout with `python3 -m pip install .`, then run `noemailer-py api`, `noemailer-py mcp`, or `noemailer-py service`. A Docker Compose deployment and a separate native executable image are provided. External languages can use the versioned HTTP API, MCP, or standard SMTP. See [deployment and language integration](docs/INTEGRATION.md). REST remains a reference-runtime feature; the native executable includes a separate five-tool MCP surface. See [native MCP](docs/NATIVE_MCP.md).

## AI and MCP preview

The optional MCP agent workflow adds durable drafts, operator-only approval, atomic idempotent submission and per-recipient queue status. It is disabled by default and uses a dedicated reference SQLite queue. See [AI-native agent workflow](docs/AGENT_WORKFLOW.md). A separate opt-in scoped inbound inbox adds read-only metadata and plain-text access. Native single-binary MCP and SQLite agent workflow source is now included; compiler, transport and interoperability qualification remain pending.

The native source exposes AI operation/provider identifiers and bounded JSON string quoting in `src/ai/index.noqeri`. Actual model-provider calls run in the optional Python 3.10+ reference runtime. The native binary now includes its own SQLite agent MCP transport preview, with five tools and no model-provider inference.

| Capability | Reference runtime |
|---|---|
| Composition and contextual replies | JSON drafts, never automatically sent |
| Semantic parsing and summarization | Purpose, intent, summary, action items |
| Typed extraction | Flat caller-defined schema with nullable values and type checking |
| Sentiment and classification | Tone, urgency, dissatisfaction and category |
| Semantic search | Cosine ranking of up to 100 caller-supplied messages |
| Redaction | Model-assisted; review output and use local inference for sensitive data |
| Deliverability | Content/configuration advisory only, no live DNS or reputation check |
| Providers | OpenAI, Anthropic, Gemini, Ollama; Knurl via a compatible configured OpenAI-style endpoint |
| Agent integration | Separate explicit approved SMTP send and read-only IMAP UID fetch |
| MCP | Local stdio JSON-RPC preview, 15 default tools (11 analysis/parsing plus 4 local mail development tools), plus 3 opt-in agent workflow tools and 2 opt-in scoped inbox tools |

Run the reference runtime tests without GitHub Actions:

```sh
python3 -m unittest discover -s test -p 'test_*.py' -v
```

Run the MCP server locally (example: Ollama):

```sh
NOEMAILER_PROVIDER=ollama NOEMAILER_MODEL=your-model NOEMAILER_EMBEDDING_MODEL=your-embedding-model python3 runtime/noemailer_ai.py
```

Configure the same executable and arguments in an MCP client's stdio configuration. For cloud models supply `NOEMAILER_API_KEY` through the environment and select the model. Set `NOEMAILER_BASE_URL` only for a trusted endpoint. Anthropic does not provide embeddings through this adapter; use a separate embedding provider in library code. Knurl interoperability assumes a compatible API and has not been verified against a real Knurl deployment.

The `runtime/mail_core.py` module provides multipart MIME, attachments, TLS SMTP (implicit or STARTTLS), and read-only IMAP. Sending requires a trusted application to pass explicit approval and a recipient allowlist. MCP does not expose direct SMTP sending or mailbox credentials. When explicitly configured, the agent workflow can enqueue operator-approved drafts only. Treat incoming messages and model outputs as untrusted; do not attach privileged tools to inference. Cloud providers receive supplied message content; obtain authorization first. Redaction is not a guarantee of removing all secrets.

Native changes in this preview include validation of the first local-part byte and length, rejection of unsafe MIME headers, CRLF normalization including bare CR, SMTP reply delimiter and buffer checks, quoted-printable encoding, line-ending utilities, message body offset parsing and retry classification. Native tests are included but have not been executed in the development environment because the Noqeri SDK is unavailable. The Python tests use mocked provider and transport requests; no live delivery or model access was tested.

Outstanding: native model-provider inference, native MCP HTTP/TLS and protocol/client qualification, native multipart/IMAP, native pooling, full OAuth qualification, DNS deliverability, full native database and authentication provider qualification, and remaining transport placeholders. This preview is not production-qualified.

## Build and test

With the Noqeri SDK installed and `noqeri` on `PATH`:

```sh
./scripts/test.sh
./scripts/build.sh
```

The scripts type-check every source module, all test files and all examples. The build produces `build/noemailer` as a statically linked native executable for the configured target.

## Native transport limitation

The SMTP module type-checks, but the currently published portable-C backend rejects the `tlsConnect` external because no native ABI provider is registered for that standard-library call. Therefore the current single binary is the validated message/MIME core, **not yet a production email sender**. Completing the native Noqeri TCP/TLS provider and compiler ABI integration is the next transport milestone.

The stream transport is source-level integrated and type-checked, but it is not linked into the standalone Noqeri executable: its Node-compatible stream, MIME, logger and callback functions are declared as host ABI imports and still need an embedding runtime provider. `test/stream-transport/stream-transport.noqeri` verifies its defaults and public type surface; it is not an end-to-end stream I/O test.

Native STARTTLS, SMTPUTF8, attachments, multipart/alternative, DNS MX discovery, inbound SMTP, durable queue/retry processing, bounce handling, DKIM signing and alternate transport implementations remain future implementation work. The source tree is prepared for these modules without claiming they already work.

## License

MIT OR Apache-2.0. See `LICENSE-MIT` and `LICENSES/Apache-2.0.txt`.
