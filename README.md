# Noemailer

Noemailer is a mail-engine project written in Noqeri. The application and protocol logic live in `.noqeri` source files.

## Implemented source modules

- `src/noemailer/validate.noqeri`: conservative ASCII mailbox validation, header-injection rejection and bounded body validation.
- `src/noemailer/mime.noqeri`: bounded RFC 5322-style headers, UTF-8 plain-text MIME body construction, CRLF normalization and SMTP dot transparency.
- `src/noemailer/smtp.noqeri`: SMTP transaction state machine for implicit TLS, EHLO, optional AUTH PLAIN, MAIL FROM, RCPT TO, DATA and QUIT.

## Single-binary build

With the Noqeri 0.1.5.4 SDK installed:

```sh
noqeri check src/main.noqeri
noqeri check src/noemailer/smtp.noqeri
noqeri run tests/validation.noqeri
noqeri run tests/mime.noqeri
noqeri build-exe src/main.noqeri build/noemailer --backend=c --static
```

The current portable-C backend produces a statically linked single executable for the core message engine.

## Important transport qualification

The SMTP source module type-checks, but the currently published Noqeri portable-C backend rejects its `tlsConnect` external symbol because no native ABI provider is registered for that standard-library call. Consequently the SMTP transport is **not yet linkable into the single binary** with this SDK build. The message validation and MIME core can be built and run now; the transport requires a supported Noqeri native TLS/TCP provider or a compiler/runtime extension. This project does not silently substitute Go, Rust, JavaScript or Python for the mail engine.

The transport currently targets implicit TLS (normally submission port 465). STARTTLS, SMTPUTF8, attachments, multipart/alternative, DNS MX discovery, inbound SMTP, persistent queue/retry processing, bounce handling and DKIM are future milestones.
