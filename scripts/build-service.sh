#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
mode="${1:-loom}"
CC="${CC:-cc}"
NOQERI="${NOQERI:-noqeri}"
profile="${NOEMAILER_PROFILE:-full}"
if [ "$mode" = loom ]; then profile="${NOEMAILER_PROFILE:-sqlite}"; fi
case "$profile" in sqlite|full) ;; *) echo "unknown profile: $profile" >&2; exit 2;; esac
case "$mode" in loom|noqeri|standalone) ;; *) echo "usage: $0 [loom|noqeri|standalone]" >&2; exit 2;; esac
# Keep generated objects private and publish only after a successful link.
tmp=$(mktemp -d "$(pwd)/build/service.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT TERM
packages="openssl sqlite3"
providers="native/service.c native/mcp.c native/inbound.c native/mail_auth.c native/dmarc.c native/net.c native/queue.c native/dkim.c native/dkim_abi.c"
defs="-DNOEMAILER_LIBRARY"
if [ "$profile" = full ]; then
  packages="$packages libpq"
  providers="$providers native/pg_queue.c native/noesql_queue.c"
else
  defs="$defs -DNOEMAILER_SQLITE_ONLY"
fi
authlibs=
if [ "${NOEMAILER_MAIL_AUTH:-0}" = 1 ]; then
  defs="$defs -DNOEMAILER_MAIL_AUTH"
  authlibs="-lspf2 -lopendkim"
fi
opt="-O2"
lto=
target=
if [ "$mode" = loom ]; then
  opt="-O3"
  # GCC LTO across generated Noqeri C and the C ABI providers. Same CC at link time.
  lto="-flto"
  if [ "${NOEMAILER_NATIVE_CPU:-0}" = 1 ]; then target="-march=native"; fi
fi
cflags=$(pkg-config --cflags $packages)
if [ "$mode" != standalone ]; then
  if [ "$mode" = loom ]; then
    "$NOQERI" check src/mime-funcs/index.noqeri --safe
    "$NOQERI" emit-c src/service.noqeri "$tmp/service.generated.c" --release
  else
    "$NOQERI" emit-c src/service.noqeri "$tmp/service.generated.c" -O2
  fi
  "$CC" -std=c11 $opt $lto $target -fno-strict-aliasing -fwrapv -ffunction-sections -fdata-sections -DNOQERI_NO_MAIN -c "$tmp/service.generated.c" -o "$tmp/service.generated.o"
  set -- "$tmp/service.generated.o"
else
  defs="$defs -DNOEMAILER_STANDALONE"
  set --
fi
for source in $providers; do
  obj="$tmp/$(basename "$source" .c).o"
  "$CC" -std=c11 $opt $lto $target -Wall -Wextra -Werror -pthread -ffunction-sections -fdata-sections $defs $cflags -c "$source" -o "$obj"
  set -- "$@" "$obj"
done
if [ "$mode" = loom ]; then
  # Loom accepts existing object paths, not -l flags. A small compiler-driver
  # adapter appends provider dependencies after those objects.
  export NOEMAILER_LINK_CC="$CC" NOEMAILER_LINK_PACKAGES="$packages" NOEMAILER_LINK_AUTH="$authlibs" NOEMAILER_LINK_TARGET="$target"
  NOQERI_LINKER="$(pwd)/scripts/loom-link-driver.sh" "$NOQERI" link "$tmp/noemailer" "$@" --static
  # Linux ELF proof: neither an interpreter nor a shared-library dependency.
  command -v readelf >/dev/null 2>&1 || { echo "readelf required to qualify Loom output" >&2; exit 1; }
  readelf -lW "$tmp/noemailer" > "$tmp/program-headers"
  readelf -dW "$tmp/noemailer" > "$tmp/dynamic"
  if grep -Eq 'INTERP|Requesting program interpreter' "$tmp/program-headers" || grep -q '(NEEDED)' "$tmp/dynamic"; then
    echo "Loom artifact unexpectedly depends on shared libraries" >&2; exit 1
  fi
else
  static=; linkopts=
  if [ "${NOEMAILER_STATIC:-0}" = 1 ]; then static=-static; linkopts=--static; fi
  libs=$(pkg-config $linkopts --libs $packages)
  "$CC" $static -pthread -Wl,--gc-sections "$@" $authlibs $libs -lresolv -lm -o "$tmp/noemailer"
fi
mv "$tmp/noemailer" build/noemailer
wc -c < build/noemailer
echo "Built NoeMailer: mode=$mode profile=$profile"
