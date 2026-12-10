#!/usr/bin/env bash
#
# 一键导卡 —— 随包 ffmpeg / ffprobe 精简构建脚本
#
# 目标：**只去掉程序用不到的外部库**（网络拉流、画质评估等），
#       保留libass字幕、libplacebo色彩处理及程序实际调用的全部编解码器与封装格式（相机素材解码、转码、工具箱格式转换、断点续传）。
#       详细说明与"为什么这么砍"见同目录 README.md 与 docs/development/PITFALLS.md（历史指南原文在 archive/migration-records/pre-layout-docs）。
#
# 用法（Windows 上，MINGW64 环境）：
#   $env:MSYSTEM='MINGW64'
#   V:\autoSD\artifacts\dev-tools\msys64\usr\bin\bash.exe -lc "bash /v/autoSD/Windows/scripts/build/ffmpeg/build-ffmpeg.sh"
#
# 可用环境变量：
#   FFMPEG_DIR   源码目录名（默认 ffmpeg-9.0.2）
#   WORK         构建目录（默认工程 artifacts/dev-tools）
#   OUT          产物输出目录（默认工程 artifacts/ffmpeg-build/out）
#   JOBS         并行编译数（默认 CPU 核数）
#   PROFILE      conservative＝只砍外部库（默认）；minimal＝再按清单精简原生编解码器（更小，需要更全的回归）
#
# ⚠️ 版本沿革（2026-09-20 起随包为 **9.0.2**）：
#    · ffmpeg 6.0 的 NVENC 检测用的是 `NV_ENC_PRESET_HQ_GUID`，该宏在 ffnvcodec 13.0（MSYS2 现装版本）里已删除
#      → configure 直接判 nvenc 不可用（报 "nvenc requested but not found"），NVENC 会整体失效，因此 6.0 不可用。
#    · 7.1 与 9.0.2 都正常（NVENC/NVDEC/QSV/AMF 全部启用）。行为差异由交付前回归（P0→P9 + 探针）覆盖。
#
set -euo pipefail

FFMPEG_DIR=${FFMPEG_DIR:-ffmpeg-9.0.2}
REPO_ROOT=$(cd "$(dirname "$0")/../../../.." && pwd)
WORK=${WORK:-$REPO_ROOT/artifacts/dev-tools}
OUT=${OUT:-$REPO_ROOT/artifacts/ffmpeg-build/out}
JOBS=${JOBS:-$(nproc)}
PROFILE=${PROFILE:-conservative}
FLAVOR=${FLAVOR:-lgpl}
PHASE=${PHASE:-configure}
CONFIGURE_SHELL=${CONFIGURE_SHELL:-/bin/sh}
CONFIGURE_DRIVER=${CONFIGURE_DRIVER:-./configure}

if [ "$FLAVOR" != "lgpl" ] && [ "$FLAVOR" != "gpl" ]; then
  echo "❌ 未知 FLAVOR: $FLAVOR（仅支持 lgpl 或 gpl）" >&2
  exit 2
fi
if [ "$FLAVOR" = "gpl" ]; then
  PROGS_SUFFIX="-gpl"
  BUILD_SUFFIX="-gpl"
else
  PROGS_SUFFIX=""
  BUILD_SUFFIX=""
fi

# 保留完整的上游源码与可重放补丁；不能只在 artifacts 构建副本里留一份手工修改。
GIT_TOOL=${GIT_TOOL:-git}
if [ "$PHASE" = "configure" ] || [ "$PHASE" = "compile" ]; then
  # 末级定向 PCM 补丁会改写早期 MOV 补丁的上下文。只在两份源码均等于实测终态时跳过前置重放。
  mov_lib="$WORK/$FFMPEG_DIR/libavformat"
  tree_matches() { [[ -f "$WORK/$FFMPEG_DIR/$1" && $(sed 's/\r$//' "$WORK/$FFMPEG_DIR/$1" | sha256sum | cut -d' ' -f1) == "$2" ]]; }
  sony_mov_ready=false
  mov_hash=$(sha256sum "$mov_lib/mov.c" | cut -d' ' -f1)
  if [[ ( "$mov_hash" == 182215522910e8b2f7e74bc1d97256f42a1a4aeb4b38b9f05c8693aabc5badc0 ||
          "$mov_hash" == 95ec7fff41ebc2f536df71cec7a0b8ab524a767e16c064339d17a155bbdc51b0 ) &&
        $(sha256sum "$mov_lib/isom.h" | cut -d' ' -f1) == af8fcd93d475011b748b37da9b1b91d2b84bb2623fbfc29ded0e4e380edc0e0a ]]; then
    sony_mov_ready=true
  fi
  PATCH_LIST=(
    libplacebo-target-peak.patch
    libplacebo-dolby-enhancement.patch
    libplacebo-dolby-ordered-pairs.patch
    libplacebo-linear-target-peak.patch
    libplacebo-dolby-el-color-fix.patch
    ffprobe-dolby-layer-roles.patch
    bluray-explicit-playlist.patch
    bluray-playlist-clock.patch
    truehd-mat-trailer.patch
    dtshd-strict-capacity.patch
    prores-invalid-colour-metadata.patch
    pq-required-inplace-memory.patch
    pq-mobius-sse2.patch
    mov-demand-audio.patch
    mov-video-packet-pts.patch
    mov-video-unique-pts.patch
    matroska-sparse-video.patch
    hls-sample-aes-transport.patch
    hls-fmp4-tfdt-clock.patch
    mov-static-s16be-demand.patch
    mov-hdr-aac-query-v1.patch
    wav-extensible-pcm24-in32.patch
    pcm-preserve-24-in-32-valid-bits.patch
    rawvideo-reference-packet.patch
    rawvideo-preview-pipe-direct.patch
  )
  # GPL 专属补丁只作用于独立 GPL 进程构建（FLAVOR=gpl），LGPL 构建不修改 libcdio。
  if [ "$FLAVOR" = "gpl" ]; then
    PATCH_LIST+=(cdio-track-timeline.patch)
  fi
  for patch in "${PATCH_LIST[@]}"; do
    patch_path="$REPO_ROOT/Windows/scripts/build/ffmpeg/patches/$patch"
    patch_args=()
    patch_git_config=()
    # 编译阶段会再次经过配置阶段的整个补丁链。后续补丁会改写早期增补的上下文。
    if [[ "$patch" == libplacebo-dolby-enhancement.patch ]] && (tree_matches libavfilter/vf_libplacebo.c 4e984eb46f52934dee8602a05622f9bc52f4f80c901f951a0c5f7e38fa91d7ee || tree_matches libavfilter/vf_libplacebo.c 1f88f21333ab9d7053a8269c1b2f7a65e872572b1997f1efb953a7f93d2caa42); then continue; fi
    if [[ "$patch" == pq-required-inplace-memory.patch ]] &&
       tree_matches libavfilter/vf_tonemap.c be431cbe8094096cc347463fd234b2fd10953c4d218a165599db7fdd700021dd &&
       tree_matches libavfilter/Makefile bbf7ad5a300e75b71487f431433c8910ad1265c534bbdae9a154e84381f7906c &&
       tree_matches libavfilter/pq_memory.c 60fbf596fac2ca7a660890a8c44cbafeaefc8a8de684cfe795f30cdd657194f9; then continue; fi
    if $sony_mov_ready; then
      case "$patch" in
        mov-demand-audio.patch|mov-video-packet-pts.patch|mov-video-unique-pts.patch|mov-static-s16be-demand.patch) continue ;;
        hls-fmp4-tfdt-clock.patch)
          if [[ $(sed 's/\r$//' "$mov_lib/hls.c" | sha256sum | cut -d' ' -f1) == 7ee79ee9a8dc32a0b6f5976cc54c7bddf2f63a2d45ba9e6d772166d9eed447cb ]]; then continue; fi ;;
      esac
    fi
    if [[ "$patch" == mov-static-s16be-demand.patch ]]; then
      if ! $sony_mov_ready; then sed -i 's/\r$//' "$mov_lib/mov.c" "$mov_lib/isom.h"; fi
      patch_git_config=(-c core.autocrlf=false -c core.eol=lf)
    fi
    if [[ "$patch" == mov-hdr-aac-query-v1.patch ]]; then
      # 两次构建都验证同一末端 MOV。只按 LF 对完全已验的前置源码追加查询。
      if tree_matches libavformat/mov.c 95ec7fff41ebc2f536df71cec7a0b8ab524a767e16c064339d17a155bbdc51b0 && $sony_mov_ready; then continue; fi
      if ! tree_matches libavformat/mov.c 182215522910e8b2f7e74bc1d97256f42a1a4aeb4b38b9f05c8693aabc5badc0; then
        echo "HDR AAC MOV 预检的冻结前置源码不符" >&2
        exit 1
      fi
      patch_git_config=(-c core.autocrlf=false -c core.eol=lf)
    fi
    if [[ "$patch" == mov-demand-audio.patch ]]; then
      patch_args=(--ignore-space-change)
    fi
    if [[ "$patch" == rawvideo-reference-packet.patch || "$patch" == rawvideo-preview-pipe-direct.patch ]]; then
      # 按上游 LF 文件逐字节重放，避免 Windows 的用户 Git 配置改写源字节。
      patch_git_config=(-c core.autocrlf=false -c core.eol=lf)
    fi
    # 唯一 PTS 补丁重写早期 PTS 补丁的末尾。仅跳过已验证的叠加源码，未知内容照常检查。
    if [[ "$patch" == mov-video-packet-pts.patch ]]; then
      mov_hash=$(sha256sum "$WORK/$FFMPEG_DIR/libavformat/mov.c" | cut -d' ' -f1)
      case "$mov_hash" in
        396645ebb7ddf4e5244b36a3433f008d54c5c744df2a0c454cb3eacfd48b032a|99508ed67611534f6bb85f162b6b502ae3004d6066a31b2692bd7d30824cddce) continue ;;
      esac
    fi
    # 两个SPDIF补丁先后修改同一文件，后者会改变前者的反向上下文。
    # 仅接受已记录、已编译验收的完整补丁链终态；未知内容仍必须通过git apply检查。
    if [[ "$patch" == truehd-mat-trailer.patch || "$patch" == dtshd-strict-capacity.patch ]]; then
      if tree_matches libavformat/spdifenc.c 9e1e15c7d0629e5e219e9a84ec7d85feea764d6d8b70e2dbf57a6639b1145efa; then
        continue
      fi
    fi
    if "$GIT_TOOL" "${patch_git_config[@]}" -C "$WORK/$FFMPEG_DIR" apply --reverse --check "${patch_args[@]}" "$patch_path" 2>/dev/null; then
      :
    elif "$GIT_TOOL" "${patch_git_config[@]}" -C "$WORK/$FFMPEG_DIR" apply --check "${patch_args[@]}" "$patch_path" 2>/dev/null; then
      "$GIT_TOOL" "${patch_git_config[@]}" -C "$WORK/$FFMPEG_DIR" apply "${patch_args[@]}" "$patch_path"
    else
      # 新解开的上游文件为 LF，Windows 工作区可能给补丁本身加了 CR。仍按完整上下文检查。
      apply_lf_patch() { sed 's/\r$//' "$patch_path" | "$GIT_TOOL" -c core.autocrlf=false -c core.eol=lf -C "$WORK/$FFMPEG_DIR" apply "${patch_args[@]}" "$@" -; }
      if ! apply_lf_patch --reverse --check 2>/dev/null; then
        apply_lf_patch --check
        apply_lf_patch
      fi
    fi
  done
fi
if [ -n "${LIBPLACEBO_PREFIX:-}" ]; then
  export PKG_CONFIG_PATH="$LIBPLACEBO_PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
fi
if [ -n "${OPTICAL_PREFIX:-}" ]; then
  export PKG_CONFIG_PATH="$OPTICAL_PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
fi
if [ -n "${BROADCAST_PREFIX:-}" ]; then
  export PKG_CONFIG_PATH="$BROADCAST_PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
fi

# 外层有界进程分别执行配置、单组目标编译与收集。默认不启动无界的整套 make。
if [ "$PHASE" = "compile" ]; then
  cd "$WORK/$FFMPEG_DIR"
  make -j"$JOBS" ${TARGETS:-ffmpeg${PROGS_SUFFIX}.exe ffprobe${PROGS_SUFFIX}.exe}
  exit
elif [ "$PHASE" = "stage" ]; then
  mkdir -p "$OUT"
  cp -f "$WORK/$FFMPEG_DIR/ffmpeg${PROGS_SUFFIX}.exe" "$WORK/$FFMPEG_DIR/ffprobe${PROGS_SUFFIX}.exe" "$OUT/"
  # LGPL 组（av*-<major>.dll）与独立 GPL 组（av*-gpl-<major>.dll）各自分组收集，禁止混用。
  for module in avcodec avdevice avfilter avformat avutil swresample swscale; do
    found=0
    for library in "$WORK/$FFMPEG_DIR/lib$module/${module}${BUILD_SUFFIX}-"*.dll; do
      [ -f "$library" ] || continue
      cp -f "$library" "$OUT/"; found=1
    done
    [ "$found" = 1 ] || { echo "缺少共享库 lib$module (suffix=$BUILD_SUFFIX)" >&2; exit 1; }
  done
  strip -s "$OUT/ffmpeg${PROGS_SUFFIX}.exe" "$OUT/ffprobe${PROGS_SUFFIX}.exe" "$OUT/"*${BUILD_SUFFIX}-*.dll
  bash "$(dirname "$0")/stage-dlls.sh" "$OUT"
  exit
elif [ "$PHASE" != "configure" ]; then
  echo "未知 PHASE: $PHASE" >&2
  exit 2
fi

echo "== 环境 =="
gcc --version | head -1
make --version | head -1
echo "  源码目录：$WORK/$FFMPEG_DIR"
echo "  输出目录：$OUT"
echo "  编译并行：$JOBS    档位：$PROFILE"

if [ ! -d "$WORK/$FFMPEG_DIR" ]; then
  echo "❌ 找不到源码目录 $WORK/$FFMPEG_DIR（先解压 ffmpeg 源码，见 README.md）"
  exit 1
fi

mkdir -p "$OUT"
cd "$WORK/$FFMPEG_DIR"

# ---------------------------------------------------------------------------
# x265 API 兼容：
#   · MSYS2 的 x265 4.3 头文件是 X265_BUILD 217 + **单指针** API（x265_picture *pic_out）；
#   · ffmpeg 7.1 只看 `X265_BUILD >= 210` 就走"分层输出"（x265_picture **），于是编译报
#     incompatible pointer type —— 7.1 需要下面的 perl 补丁把分层分支关掉；
#   · ffmpeg 9.0.2 起自带 `(X265_BUILD >= 210) && (X265_BUILD < 213)` 判断，217 直接走单指针
#     else 分支，**与 MSYS2 头文件天然一致，不需要补丁**。
# 所以这里先判断"头文件是哪种 API"+"ffmpeg 是否已自带判断"，只有确实不匹配时才打补丁。
# ---------------------------------------------------------------------------
if [ "$FLAVOR" = "gpl" ]; then
  if grep -qE 'x265_picture[[:space:]]*\*\*[[:space:]]*pic_out' /mingw64/include/x265.h; then
    X265_LAYERED_API=1
  else
    X265_LAYERED_API=0
  fi

  if [ "$X265_LAYERED_API" = "1" ]; then
    echo "== x265 头文件是分层输出新 API，跳过兼容补丁 =="
  elif grep -q 'X265_BUILD < 213' libavcodec/libx265.c; then
    echo "== x265 头文件是单指针 API，且 ffmpeg 已自带分支判断，跳过兼容补丁 =="
  else
    echo "== 应用 x265 旧 API 兼容补丁 =="
    perl -0pi -e 's/#if X265_BUILD >= 210\n    x265_picture x265pic_layers_out/#if X265_BUILD >= 210 \&\& defined(X265_LAYERED_PIC_OUT)\n    x265_picture x265pic_layers_out/' libavcodec/libx265.c
    perl -0pi -e 's/#if X265_BUILD >= 210\n    for \(i = 0; i < MAX_SCALABLE_LAYERS/#if X265_BUILD >= 210 \&\& defined(X265_LAYERED_PIC_OUT)\n    for (i = 0; i < MAX_SCALABLE_LAYERS/' libavcodec/libx265.c
    perl -0pi -e 's/#if X265_BUILD >= 210\n    x265pic_out = x265pic_lyrptr_out\[0\];/#if X265_BUILD >= 210 \&\& defined(X265_LAYERED_PIC_OUT)\n    x265pic_out = x265pic_lyrptr_out[0];/' libavcodec/libx265.c
    grep -c 'X265_LAYERED_PIC_OUT' libavcodec/libx265.c
  fi
fi

# ---------------------------------------------------------------------------
# 保留下来的外部库（每一项都对应程序里真实的调用，删任何一项都会让某个功能失效）
#   libx264   软编 H.264：工具箱「转 MP4/MOV/MKV」、转码默认编码器
#   libx265   软编 H.265：「压缩体积（轻量档）」预设、转码 h265 选项
#   libvpx    VP9：工具箱「转 WebM」、转码 vp9 选项
#   libaom    AV1 软编：转码 av1 选项
#   libdav1d  AV1 解码：以后相机素材可能用
#   lame      MP3：工具箱「转 MP3」
#   opus      Opus：工具箱「转 OGG」
#   libwebp   WebP：工具箱「转 WebP」
#   zlib      PNG 与 mp4 faststart
#   iconv     非 UTF-8 元数据（中文素材名 / 标签）
#   硬件：ffnvcodec+nvenc+nvdec（NVIDIA）、libvpl（Intel QSV）、amf（AMD）、d3d11va/dxva2（解码）
#   系统编解码桥：mediafoundation（WMV/WMA 等）
# ---------------------------------------------------------------------------
CONFIGURE_ARGS=(
  --prefix="$WORK/install"
  --arch=x86_64
  --target-os=mingw32
  --cross-prefix=
  # ⚠️ **不要**加 `--pkg-config-flags=--static`（2026-09-19 实测）：
  #    · 静态链接后 x265(29 MB)+aom(12 MB)+vpx(5 MB) 会被**两个 exe 各链一遍**（2×90 MB，比不精简还大）；
  #    · 更隐蔽的是 libzimg 的 .pc 里带 C++ 运行时（`Libs.private: -lstdc++`），
  #      `--static` 会把 **libstdc++.a 静态链进 exe** —— 实测 exe 从 23.4 MB 涨到 44.8 MB（`.data` 多出 22.5 MB），
  #      而 DLL 目录里那份 libstdc++-6.dll 仍然要被加载，等于白胖一倍。
  #    现在的做法是 exe 动态链接这些库，DLL 放进同一个目录由两个 exe 共用（见 stage-dlls.sh）。
  # ⚠️ 关键：关掉自动探测。否则会把系统里装着的 ass/freetype/fribidi/gnutls/xml2/srt/ssh/zmq/
  #    openmpt/gme/theora/speex/gsm/amr/rubberband/vidstab/vmaf/zimg/vorbis/xvid/openjpeg 一起编进去
  #    —— 这些就是现在这版 77 MB 里"程序根本用不到"的那一大半。
  --disable-autodetect
  --enable-version3
  --enable-shared
  --disable-static
  # 非 GPL 第三方库（LGPL 与 GPL 两组共用同一套非 GPL DLL，零重复）
  --enable-libvpx
  --enable-libaom
  --enable-libdav1d
  --enable-libmp3lame
  --enable-libopus
  --enable-libwebp
  --enable-libjxl
  --enable-libvvenc
  # 广电视频与字幕解码（非 GPL）：AVS3（CCTV 4K/8K）、DVB Teletext 与 ARIB STD-B24，合入共享 avcodec-63.dll。
  --enable-libuavs3d
  --enable-libzvbi
  --enable-libaribcaption
  # libzimg 提供 zscale 滤镜：转码「HDR → SDR」的 zscale + tonemap 链路必须有它
  --enable-libzimg
  # 共用一套工具支持 ASS/SRT 文本字幕和 HDR/Dolby RPU 显示转换。
  --enable-libass
  --enable-libplacebo
  # 本地蓝光播放列表由 LGPL 共享 avformat + LGPL libbluray 读取。
  --enable-libbluray
  --enable-vulkan
  --enable-zlib
  --enable-iconv
  # mingw 下 iconv 是独立库；libvpl 是 C++ 静态库，都要显式补链接参数（否则链接期报未定义符号）
  --extra-libs="-liconv -lstdc++"
  # 硬件加速与系统 Media Foundation 编码器
  --enable-ffnvcodec
  --enable-nvenc
  --enable-nvdec
  --enable-libvpl
  --enable-amf
  --enable-d3d11va
  --enable-dxva2
  --enable-mediafoundation
  # 明确不用的 FFmpeg 自有模块
  --enable-avdevice
  --disable-indevs
  --enable-indev=lavfi
  --enable-indev=dshow   # 用户显式选择采集卡/摄像头；与现有av*共享运行库，不附加第二套工具。
  --disable-outdevs      # 不输出到设备（sdl/opengl 等）
  # HLS/网络音视频复用同一套共享avformat。Windows使用系统Schannel，
  # 不再附加另一套静态FFmpeg或第三方TLS运行库。
  --enable-network
  --enable-schannel
  # 体积与产物
  --disable-debug
  --disable-doc
  --disable-htmlpages
  --disable-manpages
  --disable-podpages
  --disable-txtpages
  --disable-ffplay        # 播放器不随包发布（也就不需要 SDL2）
  --disable-sdl2
  # ⚠️ 不要加 `-ffunction-sections -fdata-sections`（2026-09-19 实测）：没有配套 `-Wl,--gc-sections` 时
  #    这两个开关只会把大量**零初始化数据从 .bss 变成 .data**，实测 exe 从 23.4 MB 涨到 44.8 MB（差 21.4 MB）。
  # pkg-config 的其它依赖也添加 /mingw64/include 与 lib，必须把私有新API放到最前，
  # 否则配置看到377，但编译/链接仍可能误用工具链里旧的360。
  --extra-cflags="-O2 -pipe${LIBPLACEBO_PREFIX:+ -I$LIBPLACEBO_PREFIX/include}${OPTICAL_PREFIX:+ -I$OPTICAL_PREFIX/include}${BROADCAST_PREFIX:+ -I$BROADCAST_PREFIX/include}"
  --extra-ldflags="${LIBPLACEBO_PREFIX:+-L$LIBPLACEBO_PREFIX/lib}${OPTICAL_PREFIX:+ -L$OPTICAL_PREFIX/lib}${BROADCAST_PREFIX:+ -L$BROADCAST_PREFIX/lib}"
)

# 独立 GPL-3.0-or-later 构建：仅启用必需的 6 项 GPL 能力并使用 -gpl 后缀实现同目录零冲突隔离。
if [ "$FLAVOR" = "gpl" ]; then
  CONFIGURE_ARGS+=(
    --enable-gpl
    --build-suffix=-gpl
    --progs-suffix=-gpl
    --enable-libx264
    --enable-libx265
    --enable-libdavs2
    --enable-libdvdread
    --enable-libdvdnav
    --enable-libcdio
    --enable-indev=libcdio
  )
fi

# 可选的冻结工具链探针缓存仅用于分段完成配置；不替换正式源码编译结果。
if [ -n "${CONFIGURE_CC:-}" ]; then
  CONFIGURE_ARGS+=(--cc="$CONFIGURE_CC" --ld="$CONFIGURE_CC")
fi
if [ -n "${CONFIGURE_TEMP_PREFIX:-}" ]; then
  CONFIGURE_ARGS+=(--tempprefix="$CONFIGURE_TEMP_PREFIX")
fi
if [ -n "${CONFIGURE_LOGFILE:-}" ]; then
  CONFIGURE_ARGS+=(--logfile="$CONFIGURE_LOGFILE")
fi

# ⚠️ libpostproc 在 ffmpeg 8.0 起已从源码树移除，`--disable-postproc` 这个开关也就不存在了
#    （直接传会被 configure 判为 "Unknown option" 而中止）。这里按当前源码树的支持情况动态追加，
#    保证同一份脚本既能编 7.x（历史版本）也能编 9.x（当前随包版本）。
if ./configure --help 2>/dev/null | grep -q -- '--disable-postproc'; then
  CONFIGURE_ARGS+=(--disable-postproc)   # 后期处理滤镜（spp/pp）：无用例
else
  echo "== 本版 ffmpeg 没有 libpostproc，跳过 --disable-postproc =="
fi

echo "== configure =="
"$CONFIGURE_SHELL" "$CONFIGURE_DRIVER" "${CONFIGURE_ARGS[@]}"
