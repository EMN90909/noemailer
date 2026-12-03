#!/usr/bin/env sh
set -eu
ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
noqeri check src/main.noqeri
noqeri check src/noemailer/smtp.noqeri
noqeri check tests/validation.noqeri
noqeri check tests/mime.noqeri
mkdir -p build
noqeri build-exe src/main.noqeri build/noemailer --backend=c --static
