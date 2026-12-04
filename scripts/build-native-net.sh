#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
cc -std=c11 -O2 -Wall -Wextra -Werror -fPIC -shared native/net.c $(pkg-config --cflags --libs openssl) -o build/libnoemailer_net.so
