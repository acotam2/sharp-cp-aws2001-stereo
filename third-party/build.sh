#!/bin/bash
# Builds everything in the packages that isn't in this repository: the static libraries, shairport-sync
# and the two tar tools for the USB sticks. Then builds stereod and speakerd against them.
#
#   third-party/build.sh          everything, into stereo-pair/speaker/ and usb/tools/
#   third-party/build.sh ffmpeg airplay   only these steps: alsa popt config mbedtls ffmpeg libgcc airplay tools
#   WORK=/some/folder           where to download and build (default /tmp/sharp-stereo-build)
#
# To use a changed library: put your own source archive in $WORK/dl under the same name, set
# SKIP_SUMS=1 and run this again. That is the relinking the LGPL asks for.
#
# Needs: bash, curl, make, autoconf, automake, libtool, autopoint, pkg-config, patch, git, ar (binutils),
# Python 3 and zig 0.17.1 (pip install ziglang==0.17.1).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(dirname "$HERE")
WORK=${WORK:-/tmp/sharp-stereo-build}
export PFX=${PFX:-/tmp/pfx} # the path ends up in the programs, so another one gives different files
# the program itself, not "python3 -m ziglang", which starts Python once for every file
export ZIG=${ZIG:-$(python3 -c 'import os, ziglang; print(os.path.dirname(ziglang.__file__) + "/zig")')}
J=-j$(( ($(nproc) + 3) / 4 + 1 ))
mkdir -p "$WORK"/{dl,src,bin} "$PFX"

# the speaker has a 32-bit ARM userland with glibc 2.23
wrap() { printf '#!/bin/sh\nexec %s "$@"\n' "$2" > "$WORK/bin/$1"; chmod +x "$WORK/bin/$1"; }
T="-target arm-linux-gnueabihf.2.23 -mcpu=cortex_a53+neon -fno-sanitize=undefined"
wrap arm-cc "$ZIG cc $T"; wrap arm-c++ "$ZIG c++ $T"; wrap arm-ar "$ZIG ar"; wrap arm-ranlib "$ZIG ranlib"
export PATH=$WORK/bin:$PATH
export CC=arm-cc CXX=arm-c++ AR=arm-ar RANLIB=arm-ranlib CFLAGS=-O2 CXXFLAGS=-O2
export PKG_CONFIG_LIBDIR=$PFX/lib/pkgconfig PKG_CONFIG_PATH=

fetch_file() { # download one file of sources.txt and check it
  local sum file url
  read -r sum file url < <(grep -F "  $1  " "$HERE/sources.txt")
  [ -f "$WORK/dl/$file" ] || { curl -fsSL --retry 3 -o "$WORK/dl/$file.part" "$url"; mv "$WORK/dl/$file.part" "$WORK/dl/$file"; }
  [ -n "${SKIP_SUMS:-}" ] || echo "$sum  $WORK/dl/$file" | sha256sum -c -
}

fetch() { # and unpack it into $WORK/src/name
  fetch_file "$1.tar.gz"
  rm -rf "$WORK/src/$1"; mkdir -p "$WORK/src/$1"
  tar xzf "$WORK/dl/$1.tar.gz" --strip-components=1 -C "$WORK/src/$1"
  cd "$WORK/src/$1"
}

build_alsa() {
  fetch alsa-lib-1.2.12
  autoreconf -fi
  ./configure --host=arm-linux-gnueabihf --prefix="$PFX" --enable-static --disable-shared --disable-python --disable-ucm --disable-old-symbols --without-libdl --with-configdir=/tmp/stereo/alsa
  make $J; make install
}

build_popt() {
  fetch popt-1.19
  autoreconf -fi
  ./configure --host=arm-linux-gnueabihf --prefix="$PFX" --enable-static --disable-shared --disable-nls
  make $J -C src; make -C src install; make install-pkgconfigDATA
}

build_config() {
  fetch libconfig-1.7.3
  ./configure --host=arm-linux-gnueabihf --prefix="$PFX" --enable-static --disable-shared --disable-cxx --disable-examples --disable-tests
  make $J; make install
}

build_mbedtls() {
  fetch mbedtls-2.28.9
  make $J lib CFLAGS=-O2
  mkdir -p "$PFX/include" "$PFX/lib"
  cp -r include/mbedtls include/psa "$PFX/include/"; cp library/*.a "$PFX/lib/"
}

build_ffmpeg() {
  fetch ffmpeg-7.1.1
  ./configure --enable-cross-compile --target-os=linux --arch=arm --cc=arm-cc --ar=arm-ar --ranlib=arm-ranlib --nm=nm \
    --prefix="$PFX" --disable-everything --disable-programs --disable-doc --disable-asm --disable-autodetect \
    --enable-decoder=alac,pcm_s16be --disable-avdevice --disable-avfilter --disable-swscale --disable-network \
    --enable-static --disable-shared
  # glibc 2.23 has this function, but zig has no header for it
  sed -i 's/^#define HAVE_SYSCTL 1/#define HAVE_SYSCTL 0/' config.h
  make $J; make install
}

build_libgcc() { # glibc loads this one while the speaker runs, and the stock firmware has none
  fetch_file libgcc1_6.0.1-0ubuntu1_armhf.deb
  mkdir -p "$WORK/libgcc" "$ROOT/stereo-pair/speaker/lib"; cd "$WORK/libgcc"
  ar x "$WORK/dl/libgcc1_6.0.1-0ubuntu1_armhf.deb"; tar xf data.tar.*
  cp lib/arm-linux-gnueabihf/libgcc_s.so.1 "$ROOT/stereo-pair/speaker/lib/"
}

build_airplay() {
  fetch shairport-sync-5.9
  # shairport-sync takes its version from git. With this it says 5.9-dirty: version 5.9 with changes
  git init -q .; git add -A; git -c user.name=build -c user.email=build@localhost commit -qm 5.9; git tag 5.9
  patch -p1 < "$ROOT/stereo-pair/src/shairport-sync.patch"
  autoreconf -fi
  CFLAGS="-O2 -I$PFX/include" CXXFLAGS="-O2 -I$PFX/include" LDFLAGS="-s -L$PFX/lib" LIBS="-lmbedtls -lmbedx509 -lmbedcrypto" \
    ./configure --host=arm-linux-gnueabihf --with-ssl=mbedtls --with-tinysvcmdns --with-blockaudio --with-stdout \
    --with-ffmpeg --with-metadata --without-configfiles --without-create-user-group --sysconfdir=/tmp/stereo
  make $J
  cp shairport-sync "$ROOT/stereo-pair/speaker/shairport-sync"
}

build_tools() { # both are static, with musl
  for t in savetree puttree; do
    "$ZIG" cc -target arm-linux-musleabihf -mcpu=cortex_a53 -Os -static -s -o "$ROOT/usb/tools/$t" "$ROOT/usb/tools/$t.c"
  done
}

together() { # run steps at the same time, each with its own log
  local pids=() n i bad=0
  for n in "$@"; do ( build_$n ) > "$WORK/$n.log" 2>&1 & pids+=($!); done
  i=0
  for n in "$@"; do
    if wait "${pids[$i]}"; then echo "$n: done"; else echo "$n: FAILED, see $WORK/$n.log"; tail -n 15 "$WORK/$n.log"; bad=1; fi
    i=$((i + 1))
  done
  return $bad
}

if [ $# -gt 0 ]; then
  together "$@"
else
  together alsa popt config mbedtls ffmpeg libgcc
  together airplay tools
  bash "$ROOT/stereo-pair/build.sh"
  echo "Compared with the programs in the release:"
  cd "$ROOT" && sha256sum -c third-party/release-programs.sha256 ||
    echo "Different is fine if you changed something, or another folder than /tmp/pfx is in PFX."
fi
