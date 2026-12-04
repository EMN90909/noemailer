#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
sh scripts/build-native-smtp.sh
"${NOQERI:-noqeri}" build test/native-smtp/abi.noqeri build/native-smtp-abi.o --backend=c -O2
"${CC:-cc}" -O2 test/native-smtp/driver.c build/native-smtp-abi.o build/libnoemailer_native.a $(pkg-config --libs openssl sqlite3) -pthread -o build/native-smtp-abi
build/native-smtp-abi | grep -Fx SMTP_ABI_OK
