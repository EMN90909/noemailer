#!/usr/bin/env sh
set -eu
ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
for source in $(find src -type f -name '*.noqeri' | sort); do
    noqeri check "$source"
done
for test_source in $(find test -type f -name '*.noqeri' | sort); do
    noqeri check "$test_source"
done
for example in $(find examples -type f -name '*.noqeri' | sort); do
    noqeri check "$example"
done
noqeri run test/mailer/validation.noqeri
noqeri run test/mime-node/mime.noqeri
noqeri run test/stream-transport/stream-transport.noqeri

noqeri run test/ai/ai.noqeri

noqeri run test/dkim/dkim.noqeri
noqeri run test/delivery-queue/policy.noqeri

sh scripts/build-native-smtp.sh
python3 -m unittest discover -s test -p 'test_*.py' -v
