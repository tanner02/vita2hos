#!/bin/sh
# Build the reviewed decoder outside the SDK. No downloads or installation.
set -eu
if [ "$#" -ne 3 ]; then
    echo 'usage: build-avc-ffmpeg.sh host|switch32 SOURCE BUILD' >&2
    exit 2
fi
mode=$1
source_dir=$(realpath "$2")
build_dir=$(realpath -m "$3")
test "$(cat "$source_dir/RELEASE")" = 8.0.1
if [ "$mode" != host ] && [ "$mode" != switch32 ]; then exit 2; fi
if [ "$source_dir" = "$build_dir" ]; then echo 'Use a separate build directory' >&2; exit 2; fi
mkdir -p "$build_dir"
cd "$build_dir"
if [ -f ffbuild/config.mak ]; then
    if [ ! -f .vita2hos-avc-build ]; then echo 'Refusing to reuse an unclaimed build' >&2; exit 2; fi
    make clean
fi
touch .vita2hos-avc-build
set -- --disable-everything --disable-autodetect --disable-programs --disable-doc \
 --disable-network --disable-pthreads --disable-w32threads --disable-os2threads \
 --disable-asm --disable-shared --enable-static --disable-avformat \
 --disable-avdevice --disable-avfilter --disable-swresample --disable-swscale \
 --enable-avcodec --enable-avutil --enable-decoder=h264,aac --enable-parser=h264,aac
if [ "$mode" = host ]; then
    set -- "$@" \
      '--extra-cflags=-O2 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer' \
      '--extra-ldflags=-fsanitize=address,undefined'
else
    : "${DEVKITPRO:?Set DEVKITPRO for the Switch ARM32 toolchain}"
    set -- "$@" --target-os=none --arch=arm --cpu=cortex-a57 --enable-cross-compile \
      "--cross-prefix=$DEVKITPRO/devkitARM/bin/arm-none-eabi-" \
      --disable-symver --enable-small --disable-debug \
      '--extra-cflags=-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIC -fno-short-enums' \
      '--extra-ldflags=-specs=nosys.specs -march=armv8-a+crc+crypto'
fi
"$source_dir/configure" "$@"
make -j "${JOBS:-4}" libavcodec/libavcodec.a libavutil/libavutil.a
