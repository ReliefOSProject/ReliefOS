#!/bin/sh
# Check offline installation media and the installed system on BIOS and UEFI.
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
build=$(realpath -e -- "${1:?pass the Arch product output directory}")
cd -- "$src"
python3 tools/ci.py manifest --root "$build"
for firmware in bios uefi; do
    SMOKE_FIRMWARE=$firmware bash scripts/ci/smoke.sh "$build"
done
