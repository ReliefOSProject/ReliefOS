#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-$src/out/tmp}/app-icons.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
python3 "$src/tools/tests/test_app_icons.py"
python3 - "$work/fixture.bmp" <<'PY'
from pathlib import Path
import struct
import sys

# A top-down 32-bit BMP with a known BGRA pixel at (10, 16) and transparent padding.
size = 32
pixels = bytearray(size * size * 4)
offset = (16 * size + 10) * 4
pixels[offset:offset + 4] = bytes((65, 196, 246, 255))
header = struct.pack("<2sIHHI", b"BM", 54 + len(pixels), 0, 0, 54)
info = struct.pack("<IiiHHIIiiII", 40, size, -size, 1, 32, 0, len(pixels), 0, 0, 0, 0)
Path(sys.argv[1]).write_bytes(header + info + pixels)
PY
${HOSTCXX:-c++} -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -fno-sanitize-recover=all -I"$src/userland/apps" \
    "$src/tests/host/test_app_icon_pixels.cpp" -o "$work/pixels"
"$work/pixels" "$work/fixture.bmp" "$work/invalid.bmp"
if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate "$src"/userland/apps/*/*.desktop
fi
