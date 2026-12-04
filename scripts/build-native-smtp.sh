#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
CC=${CC:-cc}
CFLAGS="-std=c11 -O2 -Wall -Wextra -Werror -pthread"
for name in net smtp smtp_server queue; do
  "$CC" $CFLAGS $(pkg-config --cflags openssl sqlite3) -c "native/$name.c" -o "build/$name.o"
done
ar rcs build/libnoemailer_native.a build/net.o build/smtp.o build/smtp_server.o build/queue.o
"$CC" $CFLAGS native/smtp_cli.c build/libnoemailer_native.a $(pkg-config --libs openssl sqlite3) -o build/noemailer-smtp
