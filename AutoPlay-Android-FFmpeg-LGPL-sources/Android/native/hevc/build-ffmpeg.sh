#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
export PATH="$1/mingw64/bin:/usr/bin:$PATH"
ndk="$2"
work="$3"
abi="$4"
step="$5"
case "$abi" in
    arm64) arch=aarch64; triple=aarch64-linux-android28 ;;
    x64) arch=x86_64; triple=x86_64-linux-android28 ;;
    *) exit 2 ;;
esac
mkdir -p "$work/$abi/build" "$work/$abi/tmp"
export TMPDIR="$work/$abi/tmp"
cd "$work/$abi/build"
case "$step" in
    Configure)
        bash "$work/ffmpeg-9.0.2/configure" \
            --target-os=android "--arch=$arch" --enable-cross-compile \
            "--cc=$ndk/clang.exe --target=$triple" "--ld=$ndk/clang.exe --target=$triple" \
            "--ar=$ndk/llvm-ar.exe" "--ranlib=$ndk/llvm-ranlib.exe" "--nm=$ndk/llvm-nm.exe" "--strip=$ndk/llvm-strip.exe" \
            "--host-cc=$1/mingw64/bin/gcc.exe" "--x86asmexe=$1/mingw64/bin/nasm.exe" \
            --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-debug \
            --disable-network --disable-avdevice --disable-avfilter --disable-swresample \
            --disable-gpl --disable-version3 --disable-nonfree --disable-static --enable-shared --enable-pic \
            --enable-pthreads --enable-avcodec --enable-avutil --enable-swscale --enable-avformat \
            --enable-decoder=hevc,mpeg2video,ac3_fixed,dvdsub --enable-demuxer=mpegps,mpegvideo --enable-parser=mpegvideo,ac3 \
            '--extra-ldflags=-Wl,-z,max-page-size=16384,-z,common-page-size=16384' \
            --disable-stripping
        ;;
    Avutil)
        make -j 8 libavutil/libavutil.so
        ;;
    Avcodec)
        make -j 8 libavcodec/libavcodec.so
        ;;
    Swscale)
        make -j 8 libswscale/libswscale.so
        ;;
    Avformat)
        make -j 8 libavformat/libavformat.so
        ;;
esac
