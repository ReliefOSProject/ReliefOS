#!/bin/bash
# Run existing images only. No host drive is attached unless named explicitly.
set -euo pipefail
operation=$1
output=$2
qemu=${QEMU:-qemu-system-x86_64}
fail() { printf 'run: %s\n' "$*" >&2; exit 1; }
args=(-machine q35 -m "${MEMORY:-4096}" -smp "${CPUS:-4}"
      -serial "${QEMU_SERIAL:-stdio}" -display "${QEMU_DISPLAY:-gtk}")
case ${QEMU_BOOT:-uefi} in
    bios) ;;
    uefi)
        firmware=${QEMU_FIRMWARE:-}
        if [[ -z $firmware ]]; then
            for candidate in /usr/share/edk2/x64/OVMF.4m.fd /usr/share/ovmf/OVMF.fd \
                /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/qemu/OVMF.fd; do
                if [[ -f $candidate ]]; then firmware=$candidate; break; fi
            done
        fi
        [[ -f $firmware ]] || fail 'set QEMU_FIRMWARE to an OVMF firmware image'
        args+=(-bios "$firmware") ;;
    *) fail 'QEMU_BOOT must be bios or uefi' ;;
esac
if [[ ${QEMU_KVM:-auto} == 1 || ( ${QEMU_KVM:-auto} == auto && -r /dev/kvm && -w /dev/kvm ) ]]; then
    args+=(-enable-kvm -cpu host)
else
    args+=(-cpu max)
fi
case ${QEMU_GPU:-vga} in
    vga) args+=(-vga none -device VGA,xres=1920,yres=1080) ;;
    virtio) args+=(-vga none -device virtio-vga) ;;
    virgl) args+=(-vga none -device virtio-vga-gl) ;;
    *) fail 'QEMU_GPU must be vga, virtio or virgl' ;;
esac
network=${QEMU_NET_DEVICE-e1000e}
if [[ -n $network ]]; then
    [[ $network =~ ^[a-zA-Z0-9_-]+$ ]] || fail 'invalid QEMU_NET_DEVICE'
    args+=(-netdev user,id=net0 -device "$network,netdev=net0")
fi
disk=
format=
case $operation in
    run|run-only|run-debug)
        disk=${QEMU_RUN_DISK:-$output/images/reliefos.vmdk}
        if [[ -n ${QEMU_RUN_DISK:-} ]]; then format=${QEMU_RUN_DISK_FORMAT:-qcow2}; else format=vmdk; fi
        ;;
    run-iso|run-iso-only|run-installer|run-installer-only)
        iso=$output/images/reliefos-installer.iso
        [[ -f $iso ]] || fail 'missing offline installation ISO; run make installer'
        args+=(-cdrom "$iso" -boot order=d -no-reboot)
        disk=${QEMU_INSTALLER_DISK:-}
        format=${QEMU_INSTALLER_DISK_FORMAT:-qcow2}
        ;;
    *) fail 'unknown run goal' ;;
esac
if [[ -n $disk ]]; then
    [[ -f $disk ]] || fail "disk image not found: $disk"
    case $format in raw|qcow2|vmdk) ;; *) fail 'unsupported disk image format' ;; esac
    case ${QEMU_DISK_BUS:-ahci} in
        ahci) args+=(-device ich9-ahci,id=ahci0 -device ide-hd,drive=osdisk,bus=ahci0.0) ;;
        nvme) args+=(-device nvme,drive=osdisk,serial=reliefos) ;;
        virtio) args+=(-device virtio-blk-pci,drive=osdisk,disable-legacy=on) ;;
        *) fail 'QEMU_DISK_BUS must be ahci, nvme or virtio' ;;
    esac
    # The QEMU keyval grammar uses two commas to represent a literal comma.
    args+=(-drive "file=${disk//,/,,},if=none,id=osdisk,format=$format")
fi
if [[ $operation == run-debug ]]; then
    args+=(-no-reboot -no-shutdown -S -gdb tcp:127.0.0.1:1234)
fi
exec "$qemu" "${args[@]}"
