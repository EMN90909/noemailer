# Changelog

## Unreleased — mail services

- Add reference DKIM signing, async local-recipient SMTP, SQLite durable queues and bounded workers.
- Extend stdio MCP with safe local mail development tools and add service CLI.
- Add native relaxed DKIM body canonicalization and queue retry policy; full native runtime integration remains outstanding.
- Add behavioral regression tests; execution not independently verified.


## Unreleased

- Brand NoeMailer as a product of NoeLabs by Noethric.
- Add optional Python AI, MCP stdio and explicit SMTP/IMAP reference runtime with local mocked tests.
- Harden native mailbox, MIME and SMTP validation; add quoted-printable, newline, retry and JSON quote helpers.
- Native SDK and live integration qualification remain outstanding.

## 0.3.0

- Reshaped `src/` to match the requested Nodemailer module tree using `.noqeri` source files.
- Moved validation, Base64, MIME serialization and SMTP source into their matching Noqeri modules.
- Converted the complete 94-provider service catalogue from JSON to `src/well-known/services.nqon`.
- Switched to the canonical `project.nqon` manifest and updated scripts, examples and tests for the new paths.

## 0.2.0

- Reorganized the Noqeri source tree to mirror Nodemailer subsystem boundaries.
- Added Noqeri-native module and test directories for transports, MIME, DKIM, pooling, parsing and utilities.
- Kept the single-binary Noqeri build as the project direction.
