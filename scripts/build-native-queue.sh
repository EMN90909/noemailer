#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
cc -std=c11 -O2 -Wall -Wextra -Werror -fPIC -shared native/queue.c $(pkg-config --cflags --libs sqlite3) -o build/libnoemailer_queue.so
