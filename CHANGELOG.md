# Changelog

## 0.3.0

- Reshaped `src/` to match the requested Nodemailer module tree using `.noqeri` source files.
- Moved validation, Base64, MIME serialization and SMTP source into their matching Noqeri modules.
- Converted the complete 94-provider service catalogue from JSON to `src/well-known/services.nqon`.
- Switched to the canonical `project.nqon` manifest and updated scripts, examples and tests for the new paths.

## 0.2.0

- Reorganized the Noqeri source tree to mirror Nodemailer subsystem boundaries.
- Added Noqeri-native module and test directories for transports, MIME, DKIM, pooling, parsing and utilities.
- Kept the single-binary Noqeri build as the project direction.
