#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
cc -std=c11 -O2 -Wall -Wextra -Werror -Inative native/dmarc.c test/native/test_dmarc.c -lresolv -o build/test-dmarc
build/test-dmarc
cc -std=c11 -O2 -Wall -Wextra -Werror $(pkg-config --cflags libpq openssl) -c native/pg_queue.c -o build/pg-queue-test.o
cc -std=c11 -O2 -Wall -Wextra -Werror $(pkg-config --cflags libpq openssl) -Inative test/native/test_noesql_spool.c $(pkg-config --libs libpq openssl) -o build/test-noesql-spool
build/test-noesql-spool
cc -std=c11 -O2 -Wall -Wextra -Werror -pthread $(pkg-config --cflags openssl sqlite3) native/inbound.c test/native/inbound_fixture.c $(pkg-config --libs openssl sqlite3) -o build/test-inbound
python3 test/native/test_inbound_component.py build/test-inbound
./scripts/build-native-queue.sh
python3 test/native/test_queue_accounting.py build/libnoemailer_queue.so
echo "Native component checks passed (not Noqeri executable or live database qualification)"
