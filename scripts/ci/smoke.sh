#!/usr/bin/env bash
set -euo pipefail
root=${1:?verified artifact root required}
firmware=${SMOKE_FIRMWARE:-}
case "$firmware" in
  bios) systemd_options=(--direct-root) ;;
  uefi) systemd_options=() ;;
  *) echo 'SMOKE_FIRMWARE must be bios or uefi' >&2; exit 2 ;;
esac
python3 tools/ci.py verify --root "$root"
export RELIEFOS_QMP_DIR=${RUNNER_TEMP:-/tmp}
output=out/ci-smoke/$firmware
mkdir -p "$output"
probe=$output/systemd-compat-probe
cc -static -O2 -Wall -Wextra -Werror \
    kernel/reliefnt/tools/tests/systemd_compat_runtime_probe.c -o "$probe"
python3 tools/test_arch_installer_iso.py --iso "$root/images/reliefos-installer.iso" \
    --firmware "$firmware" --output "$output/installer" --timeout 600
python3 tools/test_arch_systemd_qemu.py --disk "$root/images/reliefos.vmdk" \
    --firmwares "$firmware" "${systemd_options[@]}" --output "$output/systemd" --timeout 600 \
    --guest-check tests/integration/arch-systemd-compat.sh --guest-file "$probe"
python3 tools/ci.py verify --root "$root"
