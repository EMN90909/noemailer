#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
./scripts/build-dkim.sh
./scripts/build-native-net.sh
./scripts/build-native-queue.sh
sh scripts/build-native-smtp.sh
