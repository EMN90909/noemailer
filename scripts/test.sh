#!/usr/bin/env sh
set -eu
ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
noqeri check src/noemailer/validate.noqeri
noqeri check src/noemailer/mime.noqeri
noqeri check src/noemailer/smtp.noqeri
noqeri run test/addressparser/validation.noqeri
noqeri run test/mime-node/mime.noqeri
