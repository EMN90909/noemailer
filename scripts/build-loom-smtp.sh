#!/bin/sh
# Linux/glibc static archives required. No dynamic fallback.
set -eu
cd "$(dirname "$0")/.."
sh scripts/build-native-smtp.sh
NQ=${NOQERI:-noqeri}
CC=${CC:-cc}
"$NQ" build test/native-smtp/abi.noqeri build/native-smtp-abi.o --backend=c -O2
"$CC" -std=c11 -O2 -DNOEMAILER_LOOM -c native/smtp_cli.c -o build/loom-cli.o
set -- build/loom-cli.o build/native-smtp-abi.o build/libnoemailer_native.a
for flag in $(pkg-config --static --libs-only-l openssl sqlite3); do
    lib=$("$CC" -print-file-name="lib${flag#-l}.a")
    test -f "$lib" || { echo "Missing static archive: $lib" >&2; exit 1; }
    set -- "$@" "$lib"
done
"$NQ" link build/noemailer-loom "$@" --static
if readelf -l build/noemailer-loom | grep -q 'INTERP'; then echo "Unexpected interpreter" >&2; exit 1; fi
if readelf -d build/noemailer-loom | grep -q 'NEEDED'; then echo "Unexpected shared libraries" >&2; exit 1; fi
build/noemailer-loom abi-check | grep -Fx SMTP_ABI_OK
NOEMAILER_TEST_BIN="$PWD/build/noemailer-loom" python3 test/test_native_smtp.py -v
