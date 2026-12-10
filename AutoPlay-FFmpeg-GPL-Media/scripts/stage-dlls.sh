#!/usr/bin/env bash
#
# 把 ffmpeg.exe / ffprobe.exe 需要的**非系统 DLL**（含间接依赖）拷到产物目录。
#
# 为什么需要：MSYS2 的第三方库（x265 / aom / vpx / x264 / dav1d / opus / lame / webp / iconv / vpl…）
# 默认是**共享库**；如果不去掉它们，两个 exe 会把同一份代码各静态链一遍（实测 2×90 MB，比不精简还大）。
# 核心av*与第三方库均动态共享，两个exe及原生worker不各自内嵌一份实现。
#
# 用法：bash /w/autoSD/Windows/scripts/build/ffmpeg/stage-dlls.sh <产物目录>

set -euo pipefail
OUT=${1:?用法: stage-dlls.sh <产物目录>}
[ -d "$OUT" ] || { echo "❌ 目录不存在：$OUT"; exit 1; }

# 系统自带 DLL：不要随包发布
SYS_RE='KERNEL32|USER32|SHELL32|ADVAPI32|ole32|msvcrt|bcrypt|WS2_32|GDI32|COMDLG32|OLEAUT32|SHLWAPI|WINMM|VERSION|CRYPT32|SETUPAPI|CFGMGR32|POWRPROF|D3D11|DXGI|d3d9|dxva2|d2d1|dwrite|mfplat|mf\.|mfuuid|MFCORE|api-ms-|AVICAP32|VFW32|dwmapi|uxtheme|ntdll|bcryptprimitives|iphlpapi|secur32|normaliz'
shopt -s nocasematch
SYSTEM_DIRECTORY="$(cygpath -u "${SYSTEMROOT:-C:\Windows}")/System32"

declare -A scanned=()
copied=1
while [ "$copied" -gt 0 ]; do
  copied=0
  for f in "$OUT"/*.exe "$OUT"/*.dll; do
    [ -f "$f" ] || continue
    [[ ${scanned[$f]+yes} ]] && continue
    scanned[$f]=1
    while read -r d; do
      [ -n "$d" ] || continue
      if [[ "$d" =~ ^($SYS_RE) ]]; then continue; fi
      if [ ! -f "$OUT/$d" ]; then
          if [ -n "${LIBPLACEBO_PREFIX:-}" ] && [ -f "$LIBPLACEBO_PREFIX/bin/$d" ]; then
            cp -f "$LIBPLACEBO_PREFIX/bin/$d" "$OUT/"
            echo "  + $d  （固定的工程共享库前缀）"
            copied=$((copied + 1))
          elif [ -n "${OPTICAL_PREFIX:-}" ] && [ -f "$OPTICAL_PREFIX/bin/$d" ]; then
            cp -f "$OPTICAL_PREFIX/bin/$d" "$OUT/"
            echo "  + $d  （固定的光盘导航共享库）"
            copied=$((copied + 1))
          elif [ -n "${BROADCAST_PREFIX:-}" ] && [ -f "$BROADCAST_PREFIX/bin/$d" ]; then
            cp -f "$BROADCAST_PREFIX/bin/$d" "$OUT/"
            echo "  + $d  （固定的广电编解码共享库）"
            copied=$((copied + 1))
          elif [ -f "/mingw64/bin/$d" ]; then
            cp -f "/mingw64/bin/$d" "$OUT/"
            echo "  + $d  （被 $(basename "$f") 需要）"
            copied=$((copied + 1))
          elif [ ! -f "$SYSTEM_DIRECTORY/$d" ]; then
            echo "缺失PE依赖：$(basename "$f") -> $d" >&2
            exit 1
          fi
      fi
    done < <(objdump -p "$f" | sed -n 's/.*DLL Name: //p' | sort -u)
  done
done

echo "== 产物目录 =="
ls -l "$OUT" | awk 'NF>4 {printf "  %8.1f MB  %s\n", $5/1048576, $9}'
du -sm "$OUT" | awk '{printf "  合计 %.1f MB\n", $1}'
