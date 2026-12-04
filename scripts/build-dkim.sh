#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
cc -std=c11 -O2 -Wall -Wextra -Werror native/dkim.c $(pkg-config --cflags --libs openssl) -o build/noemailer-dkim
cc -std=c11 -O2 -Wall -Wextra -Werror -fPIC -shared -DNOEMAILER_LIBRARY native/dkim.c native/dkim_abi.c $(pkg-config --cflags --libs openssl) -o build/libnoemailer_dkim.so
