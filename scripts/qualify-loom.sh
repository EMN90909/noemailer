#!/usr/bin/env sh
# SPDX-License-Identifier: MIT OR Apache-2.0
set -eu
cd "$(dirname "$0")/.."
NOQERI="${NOQERI:-noqeri}"
if ! command -v "$NOQERI" >/dev/null 2>&1; then
  echo "BLOCKED: compatible Noqeri SDK required" >&2
  exit 77
fi
mkdir -p build
tmp=$(mktemp -d "$(pwd)/build/loom-check.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT TERM
# Actual compiler regression: accept a non-lexical borrow, reject overlap.
cat > "$tmp/borrow-ok.noqeri" <<'NQ'
let values: [u32; 2] = [1 as u32, 2 as u32]
let view: []u32 = slice(values)
print(view[0 as usize])
values[0 as usize] = 7 as u32
print(values[0 as usize])
NQ
cat > "$tmp/borrow-bad.noqeri" <<'NQ'
let values: [u32; 2] = [1 as u32, 2 as u32]
let view: []u32 = slice(values)
values[0 as usize] = 7 as u32
print(view[0 as usize])
NQ
"$NOQERI" check "$tmp/borrow-ok.noqeri" --safe
if "$NOQERI" check "$tmp/borrow-bad.noqeri" --safe; then
  echo "Leash failed to reject overlapping mutation" >&2
  exit 1
fi
"$NOQERI" check test/mime-node/bounded.noqeri --safe
"$NOQERI" build-exe test/mime-node/bounded.noqeri "$tmp/mime" --backend=c --static -O3 --safe
"$tmp/mime" > "$tmp/mime-output"
grep -Fx 'bounded MIME PASS' "$tmp/mime-output"
test "$(tail -n 1 "$tmp/mime-output")" = 0
NOEMAILER_PROFILE=sqlite ./scripts/qualify-native.sh loom sqlite
# The omitted backend must not silently become SQLite or create a queue.
rc=0
NOEMAILER_QUEUE_BACKEND=postgresql build/noemailer status "$tmp/forbidden.db" > "$tmp/unsupported" 2>&1 || rc=$?
test "$rc" = 2
grep -F 'queue backend unavailable' "$tmp/unsupported"
test ! -e "$tmp/forbidden.db"
echo "Loom SQLite service and Leash regression qualification passed"
