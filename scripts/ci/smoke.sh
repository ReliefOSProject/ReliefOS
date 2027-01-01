#!/usr/bin/env bash
set -euo pipefail
root=${1:?local Arch build output required}
firmwares=${SMOKE_FIRMWARE:-both}
case "$firmwares" in
  bios|uefi|both) ;;
  *) echo 'SMOKE_FIRMWARE must be bios, uefi or both' >&2; exit 2 ;;
esac
python3 tools/ci.py manifest --root "$root"
mkdir -p out/ci-smoke
export RELIEFOS_QMP_DIR=${RELIEFOS_QMP_DIR:-${RUNNER_TEMP:-$PWD/out/ci-smoke}}
probe=out/ci-smoke/systemd-compat-probe
cc -static -O2 -Wall -Wextra -Werror \
    kernel/reliefnt/tools/tests/systemd_compat_runtime_probe.c -o "$probe"

boot_products() {
    local firmware=$1 output=out/ci-smoke/$1 result=0
    python3 tools/test_arch_installer_iso.py --iso "$root/images/reliefos-installer.iso" \
        --firmware "$firmware" --output "$output/installer" --timeout 600 || result=$?
    python3 tools/test_arch_systemd_qemu.py --disk "$root/images/reliefos.vmdk" \
        --firmwares "$firmware" --output "$output/systemd" --timeout 600 \
        --guest-check tests/integration/arch-systemd-compat.sh --guest-file "$probe" || result=$?
    return "$result"
}

status=0
if [[ $firmwares == both ]]; then
    boot_products bios &
    bios=$!
    boot_products uefi &
    uefi=$!
    wait "$bios" || status=$?
    wait "$uefi" || status=$?
else
    boot_products "$firmwares" || status=$?
fi
if [[ $firmwares != bios ]]; then
    python3 tools/test_arch_installer_iso.py --iso "$root/images/reliefos-installer.iso" \
        --firmware uefi --media usb --memory-mib 1024 --output out/ci-smoke/uefi/installer-usb --timeout 600 || status=$?
fi
python3 tools/ci.py verify --root "$root"
exit "$status"
