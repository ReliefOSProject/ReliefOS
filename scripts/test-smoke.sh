#!/bin/sh
# Check the online installation media and the installed system on both firmwares.
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
build=$(realpath -e -- "${1:?pass the Arch product output directory}")
cd -- "$src"
python3 tools/ci.py manifest --root "$build"
for firmware in bios uefi; do
    SMOKE_FIRMWARE=$firmware bash scripts/ci/smoke.sh "$build"
done
