# Noemailer

**Noemailer is a native Noqeri mail engine.** Its repository layout deliberately follows the subsystem organization of [Nodemailer](https://github.com/nodemailer/nodemailer), while all application source and examples in this repository are `.noqeri` files. It is not a Node.js wrapper and does not embed a JavaScript mailer.

## Architecture

The source tree mirrors Nodemailer's `src/` boundaries and expands them for a compiled, single-binary Noqeri runtime:

| Subsystem | Noemailer location | Responsibility |
|---|---|---|
| Public facade | `src/noemailer.noqeri` | Stable library entry point |
| Address parser | `src/addressparser/` | Mailbox and address-list parsing |
| Base64 / quoted printable | `src/base64/`, `src/qp/` | Transfer encodings |
| DKIM | `src/dkim/` | Message parsing, canonicalization and signing |
| Mailer | `src/mailer/` | Message validation and send orchestration |
| Composer | `src/mail-composer/`, `src/mime-node/` | MIME tree and serialization |
| MIME utilities | `src/mime-funcs/` | MIME types and header helpers |
| SMTP | `src/smtp-connection/`, `src/smtp-transport/` | SMTP protocol and delivery |
| Pooling | `src/smtp-pool/` | Reusable connections and lifecycle |
| Other transports | `src/sendmail-transport/`, `src/ses-transport/`, `src/json-transport/`, `src/stream-transport/` | Delivery adapters |
| Provider presets | `src/well-known/` | Provider configuration data |
| OAuth2 | `src/xoauth2/` | OAuth2 authentication support |
| Shared | `src/shared/`, `src/errors.noqeri` | Common helpers and error model |
| Fetch | `src/fetch/` | HTTP transport support |

`test/` follows the same subsystem grouping as upstream. `examples/` contains Noqeri examples. `scripts/` contains SDK-native build and test entrypoints. No Node, TypeScript, JavaScript, Go or Rust runtime is part of the mail engine.

## Implemented today

- `src/noemailer/validate.noqeri`: conservative ASCII mailbox validation, header-injection rejection and bounded body validation.
- `src/noemailer/mime.noqeri`: bounded plain-text MIME serialization, CRLF normalization and SMTP dot transparency.
- `src/noemailer/smtp.noqeri`: SMTP transaction source for implicit TLS, EHLO, optional AUTH PLAIN, MAIL FROM, RCPT TO, DATA and QUIT.
- `test/addressparser/validation.noqeri` and `test/mime-node/mime.noqeri`: executable validation and MIME/Base64 tests.

The additional mirrored directories establish the intended module boundaries and public architecture. Their presence does **not** mean their feature implementations are complete yet. Each subsystem will be filled in incrementally with Noqeri code and tests.

## Build and test

With the Noqeri SDK installed and `noqeri` on `PATH`:

```sh
./scripts/test.sh
./scripts/build.sh
```

The build produces `build/noemailer` as a statically linked executable for the configured target.

## Native transport limitation

The SMTP module type-checks, but the currently published portable-C backend rejects the `tlsConnect` external because no native ABI provider is registered for that standard-library call. Therefore the current single binary is the validated message/MIME core, **not yet a production email sender**. Completing the native Noqeri TCP/TLS provider and compiler ABI integration is the next transport milestone.

STARTTLS, SMTPUTF8, attachments, multipart/alternative, DNS MX discovery, inbound SMTP, durable queue/retry processing, bounce handling, DKIM signing and the alternate transport implementations remain future implementation work. The repository structure is intentionally ready for those modules without claiming they already work.

## License

MIT OR Apache-2.0. See `LICENSE-MIT` and `LICENSES/Apache-2.0.txt`.
