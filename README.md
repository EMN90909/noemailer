# Noemailer

**Noemailer is a native Noqeri mail engine.** Its `src/` tree follows the subsystem layout of [Nodemailer](https://github.com/nodemailer/nodemailer), translated to `.noqeri` source files and expanded with Noqeri-native project conventions. It is not a Node.js wrapper and does not embed a JavaScript mailer.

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
- `src/mime-funcs/index.noqeri`: bounded plain-text MIME serialization, CRLF normalization and SMTP dot transparency.
- `src/smtp-transport/index.noqeri`: SMTP transaction source for implicit TLS, EHLO, optional AUTH PLAIN, MAIL FROM, RCPT TO, DATA and QUIT.
- `src/stream-transport/index.noqeri`: Nodemailer-compatible readable-stream and buffered-message transport module. Its Node.js stream, MIME, logger and callback operations are explicitly declared host ABI functions.
- `test/mailer/validation.noqeri` and `test/mime-node/mime.noqeri`: executable validation and MIME/Base64 behavior tests.
- The remaining mirrored files establish source-module boundaries. Their presence and successful type-checking do **not** imply that their feature implementations are complete; the structural smoke tests are not substitutes for behavioral tests.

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

STARTTLS, SMTPUTF8, attachments, multipart/alternative, DNS MX discovery, inbound SMTP, durable queue/retry processing, bounce handling, DKIM signing and the alternate transport implementations remain future implementation work. The source tree is prepared for these modules without claiming they already work.

## License

MIT OR Apache-2.0. See `LICENSE-MIT` and `LICENSES/Apache-2.0.txt`.
