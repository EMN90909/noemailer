#!/usr/bin/env sh
set -eu
ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
for source in $(find src -type f -name '*.noqeri' | sort); do
    noqeri check "$source"
done
for example in $(find examples -type f -name '*.noqeri' | sort); do
    noqeri check "$example"
done
mkdir -p build
noqeri build-exe src/nodemailer.noqeri build/noemailer --backend=c --static
