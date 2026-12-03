#!/bin/sh
# Capture the arguments from the public launcher without booting a guest.
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(mktemp -d)
trap 'rm -rf "$w"' EXIT HUP INT TERM
mkdir -p "$w/out/images"
touch "$w/out/images/reliefos.vmdk" "$w/out/images/reliefos-installer.iso" "$w/ovmf.fd"
cat > "$w/qemu" <<'STUB'
#!/bin/sh
printf '%s\n' "$@" > "$QEMU_CAPTURE"
STUB
chmod +x "$w/qemu"
export QEMU_CAPTURE="$w/argv" QEMU="$w/qemu" QEMU_KVM=0
for firmware in bios uefi; do
    export QEMU_BOOT="$firmware" QEMU_FIRMWARE="$w/ovmf.fd"
    for goal in run-only run-installer-only; do
        make -s -C "$src" O="$w/out" "$goal"
        grep -Fxq q35 "$w/argv"
        if [ "$firmware" = uefi ]; then
            grep -Fxq -- '-bios' "$w/argv"
            grep -Fxq "$QEMU_FIRMWARE" "$w/argv"
        else
            ! grep -Fxq -- '-bios' "$w/argv"
        fi
        case "$goal" in
            run-only) grep -Fxq "file=$w/out/images/reliefos.vmdk,if=none,id=osdisk,format=vmdk" "$w/argv" ;;
            *) grep -Fxq "$w/out/images/reliefos-installer.iso" "$w/argv"; grep -Fxq -- '-cdrom' "$w/argv" ;;
        esac
    done
done
