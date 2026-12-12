#!/usr/bin/env bash
# Builds the libraries a Kazarov game needs on the PS Vita that VitaSDK does not package: zstd (the data
# archive's compression), libiconv (legacy text encodings) and Kazarov's minimal LGPL FFmpeg (movies).
#
#   VITASDK=~/vitasdk tools/vita/deps.sh [PREFIX]
#
# PREFIX defaults to $KZ_VITA_PREFIX, else .kazarov/vita in the calling project. The game's Vita build reads
# KZ_VITA_PREFIX (cmake/KazarovVita.cmake). Each library is skipped when its stamp is already there.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
kz="$(cd "$here/../.." && pwd)"
: "${VITASDK:?set VITASDK to your VitaSDK install}"
export PATH="$VITASDK/bin:$PATH"
prefix="${1:-${KZ_VITA_PREFIX:-$PWD/.kazarov/vita}}"
jobs="${JOBS:-$(nproc)}"
mkdir -p "$prefix/include" "$prefix/lib"
prefix="$(cd "$prefix" && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

cflags="-O2 -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -fno-pic"

fetch() { # url sha256 file
    curl -fsSL --retry 3 -o "$3" "$1"
    echo "$2  $3" | sha256sum -c --quiet -
}

ZSTD_VERSION=1.5.7
ZSTD_SHA256=eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3
if [ ! -f "$prefix/lib/libzstd.a" ]; then
    fetch "https://github.com/facebook/zstd/releases/download/v$ZSTD_VERSION/zstd-$ZSTD_VERSION.tar.gz" \
        "$ZSTD_SHA256" "$work/zstd.tar.gz"
    tar -xzf "$work/zstd.tar.gz" -C "$work"
    # Decompression only is needed, but the whole library is small; threads off (the game decodes on its own threads).
    make -C "$work/zstd-$ZSTD_VERSION/lib" -j"$jobs" libzstd.a CC=arm-vita-eabi-gcc AR=arm-vita-eabi-ar \
        CFLAGS="$cflags" ZSTD_LEGACY_SUPPORT=0
    cp "$work/zstd-$ZSTD_VERSION/lib/libzstd.a" "$prefix/lib/"
    cp "$work/zstd-$ZSTD_VERSION/lib/"{zstd.h,zstd_errors.h,zdict.h} "$prefix/include/"
fi

LIBICONV_VERSION=1.18
LIBICONV_SHA256=3b08f5f4f9b4eb82f151a7040bfd6fe6c6fb922efe4b1659c66ea933276965e8
if [ ! -f "$prefix/lib/libiconv.a" ]; then
    fetch "https://ftp.gnu.org/pub/gnu/libiconv/libiconv-$LIBICONV_VERSION.tar.gz" "$LIBICONV_SHA256" \
        "$work/libiconv.tar.gz"
    tar -xzf "$work/libiconv.tar.gz" -C "$work"
    (cd "$work/libiconv-$LIBICONV_VERSION" \
        && CC=arm-vita-eabi-gcc AR=arm-vita-eabi-ar RANLIB=arm-vita-eabi-ranlib CFLAGS="$cflags" \
            ./configure --host=arm-vita-eabi --prefix="$prefix" --disable-shared --enable-static --disable-nls >/dev/null \
        && make lib/localcharset.h -j"$jobs" >/dev/null \
        && make -C lib -j"$jobs" >/dev/null \
        && make -C libcharset install-lib >/dev/null \
        && make -C lib install-lib >/dev/null \
        && cp include/iconv.h.inst "$prefix/include/iconv.h")
fi

python3 "$kz/tools/ffmpeg/kz-ffmpeg" --target vita-arm --out "$prefix/ffmpeg" --jobs "$jobs"
echo "Vita dependencies in $prefix"
