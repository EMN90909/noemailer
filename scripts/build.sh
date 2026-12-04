#!/usr/bin/env sh
set -eu
ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
NOQERI="${NOQERI:-noqeri}"
find src examples -type f -name '*.noqeri' | sort | while IFS= read -r source; do
    "$NOQERI" check "$source"
done
# Build the actual mail service, not the previous banner-only smoke executable.
exec ./scripts/build-service.sh "${1:-loom}"
