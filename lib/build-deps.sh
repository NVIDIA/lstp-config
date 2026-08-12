#!/bin/sh
# SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Build static libyaml + libusb (no libusb-1.0-0-dev / libyaml-dev).
#
# Environment (optional):
#   VENDOR_SRC    — download/build dir (default: build/deps/src)
#   VENDOR_PREFIX — install dir (default: build/deps/native)
#   CC            — compiler (default: gcc)
#   VENDOR_HOST   — autotools --host for cross-compile (e.g. x86_64-linux-gnu)
#
# Still required on the build machine:
#   gcc, make, wget or curl, tar
# Optional for libusb autotools: autoconf, automake, libtool (only if configure missing)
#
# Usage: ./lib/build-deps.sh

set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="${VENDOR_SRC:-$ROOT/build/deps/src}"
PREFIX="${VENDOR_PREFIX:-$ROOT/build/deps/native}"
CC="${CC:-gcc}"
HOST_ARG=""
if [ -n "${VENDOR_HOST:-}" ]; then
	HOST_ARG="--host=$VENDOR_HOST"
fi
JOBS="$(nproc 2>/dev/null || echo 2)"

LIBYAML_VER=0.2.5
LIBUSB_VER=1.0.27

mkdir -p "$SRC" "$PREFIX"

fetch() {
	url="$1"
	file="$2"
	if [ -f "$SRC/$file" ]; then
		return 0
	fi
	if command -v wget >/dev/null 2>&1; then
		wget -O "$SRC/$file" "$url"
	elif command -v curl >/dev/null 2>&1; then
		curl -fsSL -o "$SRC/$file" "$url"
	else
		echo "error: need wget or curl to download $url" >&2
		exit 1
	fi
}

echo "==> libyaml $LIBYAML_VER"
fetch "https://github.com/yaml/libyaml/releases/download/$LIBYAML_VER/yaml-$LIBYAML_VER.tar.gz" \
	"yaml-$LIBYAML_VER.tar.gz"
rm -rf "$SRC/yaml-$LIBYAML_VER"
tar -xzf "$SRC/yaml-$LIBYAML_VER.tar.gz" -C "$SRC"
(
	cd "$SRC/yaml-$LIBYAML_VER"
	LIBYAML_CFLAGS="${CFLAGS:--g -O2} -Wno-unused-value"
	CC="$CC" CFLAGS="$LIBYAML_CFLAGS" \
		./configure --prefix="$PREFIX" $HOST_ARG --enable-static --disable-shared
	CC="$CC" make -C src -j"$JOBS"
	CC="$CC" make -C include install
	CC="$CC" make -C src install
	CC="$CC" make install-pkgconfigDATA
)

echo "==> libusb $LIBUSB_VER (static, udev disabled for fewer host deps)"
fetch "https://github.com/libusb/libusb/releases/download/v$LIBUSB_VER/libusb-$LIBUSB_VER.tar.bz2" \
	"libusb-$LIBUSB_VER.tar.bz2"
rm -rf "$SRC/libusb-$LIBUSB_VER"
tar -xjf "$SRC/libusb-$LIBUSB_VER.tar.bz2" -C "$SRC"
(
	cd "$SRC/libusb-$LIBUSB_VER"
	if [ ! -x configure ]; then
		if command -v autoreconf >/dev/null 2>&1; then
			autoreconf -fi
		else
			echo "error: libusb needs autoreconf; install autoconf automake libtool" >&2
			exit 1
		fi
	fi
	./configure --prefix="$PREFIX" $HOST_ARG \
		--enable-static --disable-shared \
		--disable-udev
	CC="$CC" make -j"$JOBS"
	CC="$CC" make install
)

# Drop host-specific absolute paths from libtool/pkg-config metadata.
sanitize_install_metadata() {
	for pc in "$PREFIX/lib/pkgconfig"/*.pc; do
		[ -f "$pc" ] || continue
		sed -i 's|^prefix=.*|prefix=${pcfiledir}/../..|' "$pc"
	done

	for la in "$PREFIX/lib"/*.la; do
		[ -f "$la" ] || continue
		sed -i \
			-e 's/^installed=yes/installed=no/' \
			-e "s|^libdir=.*|libdir='\${prefix}/lib'|" \
			"$la"
	done
}

sanitize_install_metadata

echo "==> done: $PREFIX"
echo "    lib: $PREFIX/lib/libyaml.a $PREFIX/lib/libusb-1.0.a"
echo "    run: make"
