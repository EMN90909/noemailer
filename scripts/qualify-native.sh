#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
mode="${1:-noqeri}"
backend="${2:-sqlite}"
case "$mode" in loom|noqeri|standalone) ;; *) exit 2 ;; esac
if [ "$mode" != standalone ] && ! command -v "${NOQERI:-noqeri}" >/dev/null 2>&1; then
  echo "BLOCKED: Noqeri SDK with registered mail ABI is required; not falling back to standalone" >&2
  exit 77
fi
if [ "$backend" != sqlite ]; then export NOEMAILER_PROFILE=full; fi
./scripts/build-service.sh "$mode"
mkdir -p build
cc -std=c11 -O2 -Wall -Wextra -Werror -Inative native/dmarc.c test/native/test_dmarc.c -lresolv -o build/test-dmarc
build/test-dmarc
python3 test/native/qualify_service.py build/noemailer --backend "$backend"
if [ "$backend" = sqlite ]; then python3 test/native/qualify_mcp.py build/noemailer; fi
echo "Qualification passed: mode=$mode backend=$backend"
