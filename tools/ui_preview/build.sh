#!/usr/bin/env bash
# Render the base station screens on the PC, from the real UI code.
# Needs: g++, python3 (or python) + Pillow, and the LovyanGFX sources (for the font files): one
# `pio run -e base_cyd` first, or point LGFX_DIR at another LovyanGFX/src.
# Usage: [LGFX_DIR=/path/LovyanGFX/src] [CXX=g++] [PYTHON=python] tools/ui_preview/build.sh [output dir]
#        (default output: docs/img/ui)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
fw="$repo/firmware"
out="${1:-$repo/docs/img/ui}"
lgfx="${LGFX_DIR:-$fw/.pio/libdeps/base_cyd/LovyanGFX/src}"
[ -d "$lgfx" ] || { echo "LovyanGFX not found at $lgfx: run 'pio run -e base_cyd' in firmware/ first or set LGFX_DIR"; exit 1; }
cxx="${CXX:-g++}"
py="${PYTHON:-}"
if [ -z "$py" ]; then
    if python3 -c "import PIL" >/dev/null 2>&1; then py=python3; else py=python; fi
fi
extra=()
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) extra+=(-D _POSIX_THREAD_SAFE_FUNCTIONS -static) ;; esac   # localtime_r on MinGW
mkdir -p "$out"
tmp="$(mktemp -d)"
"$cxx" -std=gnu++17 -O1 -Wall -Wno-unused-parameter -Wno-unused-variable \
    -D TM_RELAY_ACTIVE_HIGH=1 -D TM_LCD_ST7789=1 -D TM_NATIVE_PREVIEW=1 ${extra[@]+"${extra[@]}"} \
    -I "$here/fake" -I "$lgfx" -I "$fw/src/base" -I "$fw/lib/tm_control/src" -I "$fw/lib/tm_util/src" -I "$fw/lib/tm_protocol/src" -I "$fw/lib/tm_sync/src" \
    "$here/preview_main.cpp" "$here/fake_env.cpp" "$here/fake_lgfx.cpp" \
    "$fw/src/base/ui.cpp" "$fw/src/base/ui_menu.cpp" "$fw/src/base/history.cpp" "$fw/src/base/status_text.cpp" \
    "$fw"/lib/tm_control/src/*.cpp \
    -o "$tmp/ui_preview"
"$tmp/ui_preview" "$tmp"
"$py" "$here/ppm2png.py" "$tmp" "$out"
rm -rf "$tmp"
