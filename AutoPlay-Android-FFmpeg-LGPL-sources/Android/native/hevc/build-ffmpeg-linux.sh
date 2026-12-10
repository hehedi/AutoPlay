#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
root="$1"
abi="$2"
step="$3"
work="${HEVC_BUILD_ROOT:-$root/artifacts/android/hevc-native}"
llvm="$work/llvm-linux/toolchain/usr/lib/llvm-20/bin"
export LD_LIBRARY_PATH="$work/llvm-linux/toolchain/usr/lib/x86_64-linux-gnu:$work/llvm-linux/toolchain/usr/lib/llvm-20/lib"
export PATH="$llvm:/usr/bin:/bin"
android_sdk="${HEVC_ANDROID_SDK:-$root/artifacts/android/toolchain/android-ndk-r30/toolchains/llvm/prebuilt/windows-x86_64}"
sysroot="$android_sdk/sysroot"
resource="$android_sdk/lib/clang/21"
source="$work/ffmpeg-9.0.2"
native="$root/Android/native/hevc"
stage="$work/$abi"
case "$abi" in
    arm64) arch=aarch64; triple=aarch64-linux-android28 ;;
    x64) arch=x86_64; triple=x86_64-linux-android28 ;;
    *) exit 2 ;;
esac
mkdir -p "$stage/linux-build" "$stage/linux-tmp"
export TMPDIR="$stage/linux-tmp"
cd "$stage/linux-build"
cc=("$llvm/clang" "--target=$triple" "--sysroot=$sysroot" "-resource-dir=$resource")
ld=("--ld-path=$llvm/ld.lld" "--rtlib=compiler-rt" "-Wl,-z,max-page-size=16384,-z,common-page-size=16384")
case "$step" in
    Configure)
        bash "$source/configure" \
            --target-os=android "--arch=$arch" --enable-cross-compile \
            "--cc=${cc[*]}" "--ld=${cc[*]} ${ld[0]} ${ld[1]}" \
            "--ar=$llvm/llvm-ar" "--ranlib=$llvm/llvm-ranlib" "--nm=$llvm/llvm-nm" "--strip=$llvm/llvm-strip" \
            --host-cc=/usr/bin/gcc --x86asmexe=/usr/bin/nasm \
            "--ln_s=cp -rf" \
            --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-debug \
            --disable-network --disable-avdevice --disable-avfilter --enable-swresample \
            --disable-gpl --disable-version3 --disable-nonfree --disable-static --enable-shared --enable-pic \
            --enable-pthreads --enable-zlib --enable-avcodec --enable-avutil --enable-swscale --enable-avformat \
            --enable-decoder=hevc,h264,mpeg2video,mpeg4,vp8,vp9,prores,dnxhd,mjpeg,vc1,aac,aac_latm,ac3,ac3_fixed,eac3,truehd,mlp,dca,flac,opus,mp3,vorbis,alac,pcm_bluray,pcm_dvd,pcm_s16be,pcm_s16le,pcm_s24be,pcm_s24le,pcm_s32be,pcm_s32le,pcm_f32le,pcm_u8,dvdsub,pgssub,dvbsub,subrip,ass,ssa,webvtt,movtext,text \
            --enable-demuxer=mov,matroska,mxf,mpegts,mpegps,mpegvideo,avi,flv,srt,webvtt,ass \
            --enable-parser=h264,hevc,mpegvideo,mpeg4video,vp8,vp9,aac,aac_latm,ac3,dca,mlp,flac,opus,vorbis,mpegaudio \
            --enable-bsf=hevc_mp4toannexb,h264_mp4toannexb,dca_core,truehd_core \
            "--extra-ldflags=${ld[2]}" --disable-stripping
        ;;
    Avutil)
        make -j 8 libavutil/libavutil.so
        ;;
    Swresample)
        make -j 8 libswresample/libswresample.so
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
    Bridge)
        for lib in avcodec avutil swscale swresample avformat; do
            cp -L "lib$lib/lib$lib.so" "$stage/lib$lib.so"
            "$llvm/llvm-strip" --strip-unneeded "$stage/lib$lib.so"
        done
        "${cc[@]}" "${ld[@]}" -std=c17 -O2 -shared -fPIC -Wall -Wextra -Werror -fvisibility=hidden \
            -Wl,--no-undefined,-soname,libautoplay_hevc.so -I. -I"$source" \
            "$native/autoplay_hevc.c" "$native/autoplay_media_bridge.c" -L"$stage" -lavformat -lavcodec -lavutil -lswscale -lswresample -landroid -lnativewindow -lm \
            -o "$stage/libautoplay_hevc.so"
        ;;
    *) exit 2 ;;
esac
