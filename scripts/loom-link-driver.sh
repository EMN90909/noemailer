#!/usr/bin/env sh
# SPDX-License-Identifier: MIT OR Apache-2.0
# Invoked by Noqeri Loom, not by the service at runtime.
set -eu
: "${NOEMAILER_LINK_CC:?missing compiler}" "${NOEMAILER_LINK_PACKAGES:?missing provider packages}"
libs=$(pkg-config --static --libs $NOEMAILER_LINK_PACKAGES)
exec "$NOEMAILER_LINK_CC" -O3 -flto ${NOEMAILER_LINK_TARGET:-} -pthread -Wl,-s "$@" ${NOEMAILER_LINK_AUTH:-} $libs -lresolv -lm
