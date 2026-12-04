#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
# Explicit native object linkage; no external-symbol fallback.
case "${1:-noqeri}" in
  noqeri)
    "${NOQERI:-noqeri}" emit-c src/service.noqeri build/service.generated.c -O2
    cc -std=c11 -O2 -DNOQERI_NO_MAIN -c build/service.generated.c -o build/service.generated.o
    entry=build/service.generated.o
    mode=
    ;;
  standalone)
    entry=
    mode=-DNOEMAILER_STANDALONE
    ;;
  *) echo "usage: $0 [noqeri|standalone]" >&2; exit 2 ;;
esac
static=
linkopts=
if [ "${NOEMAILER_STATIC:-0}" = 1 ]; then static=-static; linkopts=--static; fi
authflags=
authlibs=
if [ "${NOEMAILER_MAIL_AUTH:-0}" = 1 ]; then
  authflags=-DNOEMAILER_MAIL_AUTH
  authlibs='-lspf2 -lopendkim -lresolv'
fi
cc -std=c11 -O2 -Wall -Wextra -Werror -pthread $authflags $mode $static -DNOEMAILER_LIBRARY native/service.c native/inbound.c native/mail_auth.c native/dmarc.c native/pg_queue.c native/noesql_queue.c native/net.c native/queue.c native/dkim.c native/dkim_abi.c $entry $(pkg-config --cflags openssl sqlite3 libpq) $(pkg-config $linkopts --libs openssl sqlite3 libpq) $authlibs -lresolv -o build/noemailer
