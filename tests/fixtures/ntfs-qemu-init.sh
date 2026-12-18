#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
export PATH=/usr/bin LANG=C.UTF-8
exec </dev/console >/dev/ttyS0 2>&1
finish() {
    local status=$?
    if [[ ${RELIEFOS_NTFS_RECOVERY_ROOT:-} ]]; then umount /recovery || status=1; fi
    echo "NTFS_TEST_RESULT=$status"
    /poweroff
}
trap finish EXIT
set -ex

reliefos_driver=
if [[ -f /etc/ntfs-test-reliefos ]]; then
    reliefos_driver=1
    export NTFS_TEST_RELIEFOS=1
fi
if [[ -f /etc/ntfs-test-recovery-disk ]]; then
    mkdir /recovery
    mount -t ext4 /dev/vdb /recovery
    export RELIEFOS_NTFS_RECOVERY_ROOT=/recovery/ntfs
    if [[ -f /recovery/stop-after-sync ]]; then
        read -r SLATE_NTFS_TEST_REPAIR_STOP_AFTER_SYNC </recovery/stop-after-sync
        export SLATE_NTFS_TEST_REPAIR_STOP_AFTER_SYNC
    fi
fi

# Read the guest's published mount state without touching the NTFS volume.
ntfs_mounted() {
    local id parent device root point options rest
    while read -r id parent device root point options rest; do
        if [[ $point == /mnt && ,$options, == *,$1,* ]]; then return 0; fi
    done </proc/self/mountinfo
    return 1
}

# Retain the daemon PID for explicit disconnect and final-close assertions.
mount_ntfs() {
    local mode=$1 device=$2 options=${3:-} attempt
    if [[ $reliefos_driver ]]; then
        local readonly=()
        [[ $mode != ro ]] || readonly=(--readonly)
        reliefos-ntfs -f "${readonly[@]}" "$device" /mnt &
    else
        lowntfs-3g -o "$mode,norecover,no_detach${options:+,$options}" "$device" /mnt &
    fi
    daemon=$!
    for (( attempt = 0; attempt < 200; ++attempt )); do
        if ntfs_mounted "$mode" && [[ -f /mnt/seed.txt ]]; then return 0; fi
        if ! kill -0 "$daemon" 2>/dev/null; then
            wait "$daemon"
            return 1
        fi
        sleep .02
    done
    return 1
}

unmount_ntfs() {
    umount /mnt
    wait "$daemon"
}

if [[ -f /etc/ntfs-test-dirty-refusal ]]; then
    # The fixture has the on-disk dirty flag set but a clean $LogFile.
    # An automatic read-only fallback is fine, but exposing writes is not.
    if [[ $reliefos_driver ]]; then
        if mount_ntfs rw /dev/vda || kill -0 "$daemon" 2>/dev/null; then
            echo 'Dirty NTFS did not refuse the writable mount'
            exit 1
        fi
        mount_ntfs ro /dev/vda
        [[ $(cat /mnt/seed.txt) == 'ReliefOS NTFS read fixture' ]]
        unmount_ntfs
        exit 0
    fi
    bad=0
    ntfs-3g.probe --readonly /dev/vda
    if ntfs-3g.probe --readwrite /dev/vda; then
        echo 'Dirty NTFS was reported writable by ntfs-3g.probe'
        bad=1
    fi
    for driver in lowntfs-3g ntfs-3g; do
        for policy in norecover recover; do
            if "$driver" -o "rw,$policy" /dev/vda /mnt; then
                while read -r id parent device root point options rest; do
                    if [[ $point == /mnt && ,$options, == *,rw,* ]]; then
                        echo "Dirty NTFS admitted a writable mount: $driver $policy"
                        bad=1
                    fi
                done </proc/self/mountinfo
                [[ $(cat /mnt/seed.txt) == 'ReliefOS NTFS read fixture' ]]
                umount /mnt
            fi
        done
    done
    mount -t lowntfs-3g -o ro /dev/vda /mnt
    [[ $(cat /mnt/seed.txt) == 'ReliefOS NTFS read fixture' ]]
    umount /mnt
    [[ $bad == 0 ]]
    exit 0
fi

if [[ -f /etc/ntfs-test-rename-crash ]]; then
    mount_ntfs rw /dev/vda
    /probe rename-replace
    sync -f /mnt
    unmount_ntfs
    exit 0
fi
if [[ -f /etc/ntfs-test-rename-recover ]]; then
    mount_ntfs rw /dev/vda
    sync -f /mnt
    unmount_ntfs
    exit 0
fi

if [[ -f /etc/ntfs-test-mutation-crash || -f /etc/ntfs-test-mutation-recover ]]; then
    mount_ntfs rw /dev/vda
    if [[ -f /etc/ntfs-test-mutation-crash ]]; then
        read -r operation </mnt/operation
        /probe crash-mutation "$operation"
    fi
    /probe crash-mutation-check
    if [[ -d /mnt/empty-dir ]]; then [[ -z $(ls -A /mnt/empty-dir) ]]; fi
    sync -f /mnt
    unmount_ntfs
    exit 0
fi

if [[ -f /etc/ntfs-test-lifecycle ]]; then
    export NTFS_DEVICE=/dev/vda
    ulimit -c 0
    mount_ntfs rw "$NTFS_DEVICE"
    for mode in file-lifetime symlink-lifetime dir-lifetime concurrent-replace; do
        /probe "$mode" /mnt
    done
    if [[ $reliefos_driver ]]; then /probe nested-lifetime /mnt; fi
    unmount_ntfs
    exit 0
fi
if [[ -f /etc/ntfs-test-orphan-remount ]]; then
    export NTFS_DEVICE=/dev/vda
    mount_ntfs rw "$NTFS_DEVICE"
    /probe orphan-remounted
    unmount_ntfs
    exit 0
fi
if [[ -f /etc/ntfs-test-orphan || -f /etc/ntfs-test-orphan-power-loss ||
      -f /etc/ntfs-test-orphan-clean ]]; then
    export NTFS_DEVICE=/dev/vda
    ulimit -c 0
    mount_ntfs rw "$NTFS_DEVICE"
    exec 6<>/mnt/orphan-held
    /probe orphan-setup
    if [[ -f /etc/ntfs-test-orphan-power-loss ]]; then
        # The host cuts VM power while fd 6 and the daemon are still alive.
        echo NTFS_ORPHAN_CUT_POWER
        sleep infinity
        exit 1
    fi
    if [[ ! -f /etc/ntfs-test-orphan-clean ]]; then
        kill -KILL "$daemon"
        wait "$daemon" || [[ $? == 137 ]]
        exec 6>&-
        umount /mnt
    else
        exec 6>&-
        unmount_ntfs
    fi
    mount_ntfs rw "$NTFS_DEVICE"
    /probe orphan-remounted
    unmount_ntfs
    exit 0
fi

wait_usb_device() {
    local attempt device
    for (( attempt = 0; attempt < 500; ++attempt )); do
        for device in /dev/sd?; do
            if test -b "$device"; then
                printf '%s\n' "$device"
                return 0
            fi
        done
        sleep .02
    done
    return 1
}

if ! test -b /dev/vda; then
    export NTFS_DEVICE
    NTFS_DEVICE=$(wait_usb_device)
    name=${NTFS_DEVICE##*/}
    sequence=$(cat "/sys/class/block/$name/diskseq")
    point=/run/media/0/$name-$sequence
    if [[ $reliefos_driver ]]; then
        /fileman-volume-helper mount "$name" "$sequence"
        test "$(cat "$point/seed.txt")" = 'ReliefOS NTFS read fixture'
        if touch "$point/readonly"; then exit 16; fi
        exec 9<"$point/seed.txt"
        if /fileman-volume-helper eject "$name" "$sequence"; then exit 17; fi
        test -r "$point/seed.txt"
        exec 9<&-
        /fileman-volume-helper eject "$name" "$sequence"
        test ! -e "$point"
    fi
    mount_ntfs rw "$NTFS_DEVICE"
    /probe usb-removal
    daemon_status=0
    wait "$daemon" || daemon_status=$?
    if [[ $reliefos_driver ]]; then
        test "$daemon_status" = 19 # ENODEV from the removed block device.
    else
        test "$daemon_status" = 0
    fi
    NTFS_DEVICE=$(wait_usb_device)
    mount_ntfs ro "$NTFS_DEVICE"
    test "$(cat /mnt/hotplug)" = 'before removal'
    unmount_ntfs
    exit 0
fi

if test -b /dev/nvme0n1; then
    NTFS_DEVICE=/dev/nvme0n1p1
    safety_disks=(/dev/vda /dev/vdb)
else
    NTFS_DEVICE=/dev/vda
    if test -b /dev/vda1; then NTFS_DEVICE=/dev/vda1; fi
    safety_disks=(/dev/vdb /dev/vdc)
fi
export NTFS_DEVICE
# The runner may attach two separate readonly safety fixtures.
if test -b "${safety_disks[0]}"; then
    ntfs-3g.probe --readonly "${safety_disks[0]}"
    if ntfs-3g.probe --readwrite "${safety_disks[0]}"; then exit 13; fi
    # A requested writable mount may safely fall back to read-only.
    if mount_ntfs rw "${safety_disks[0]}"; then
        if touch /mnt/unsafe; then exit 14; fi
        unmount_ntfs
    elif ntfs_mounted ro; then
        unmount_ntfs
    fi
    for device in "${safety_disks[@]}"; do
        mount_ntfs ro "$device"
        test "$(cat /mnt/seed.txt)" = 'ReliefOS NTFS read fixture'
        unmount_ntfs
    done
fi
ls -l /dev/fuse "$NTFS_DEVICE"
cat /proc/filesystems
stat "$NTFS_DEVICE"
blkid "$NTFS_DEVICE"
ntfs-3g.probe --readonly "$NTFS_DEVICE"
mount_ntfs ro "$NTFS_DEVICE"
cat /proc/self/mountinfo
ls -la /mnt
cat /mnt/seed.txt
test "$(cat /mnt/seed.txt)" = 'ReliefOS NTFS read fixture'
if touch /mnt/readonly; then exit 11; fi
df /mnt
unmount_ntfs
if [[ $reliefos_driver ]]; then /mount-probe "$NTFS_DEVICE"; fi
mount_ntfs rw "$NTFS_DEVICE" streams_interface=xattr
mkdir /mnt/folder
printf 'one\n' > /mnt/folder/small.txt
printf 'two\n' >> /mnt/folder/small.txt
cat /mnt/folder/small.txt
printf 'NTFS writer\n' > /mnt/folder/small.txt
cmp /mnt/folder/small.txt <(printf 'NTFS writer\n')
dd if=/dev/zero of=/mnt/folder/data.bin bs=64K count=120 iflag=fullblock conv=fsync status=none
test "$(stat -c %s /mnt/folder/data.bin)" = 7864320
mv /mnt/folder/data.bin /mnt/folder/资料.bin
truncate -s 5242880 /mnt/folder/资料.bin
test "$(stat -c %s /mnt/folder/资料.bin)" = 5242880
cp /probe /mnt/exec-probe
chmod +x /mnt/exec-probe
ln /mnt/folder/small.txt /mnt/hardlink
ln -s folder/small.txt /mnt/symlink
cmp /mnt/hardlink /mnt/symlink
/probe
sync -f /mnt
mount -o remount,ro /mnt
if touch /mnt/remount-readonly; then exit 15; fi
mount -o remount,rw /mnt
touch /mnt/remount-writable
unmount_ntfs
mount_ntfs ro "$NTFS_DEVICE" streams_interface=xattr
/probe persisted-metadata
test "$(stat -c %s /mnt/folder/资料.bin)" = 5242880
test "$(cat /mnt/hardlink)" = 'NTFS writer'
test "$(dd if=/mnt/shared bs=1 count=3 status=none)" = mxc
test "$(dd if=/mnt/shared bs=1 skip=8192 count=1 status=none)" = z
cat /mnt/symlink
unmount_ntfs
cat >/etc/ntfs-user-map <<'EOF'
1000::S-1-5-21-3141592653-589793238-462643383-1008
1001::S-1-5-21-3141592653-589793238-462643383-1009
::S-1-5-21-3141592653-589793238-462643383-10000
EOF
mount_ntfs rw "$NTFS_DEVICE" acl,usermapping=/etc/ntfs-user-map
/probe permissions
unmount_ntfs
mount_ntfs rw "$NTFS_DEVICE"
exec 6<>/mnt/daemon-recovery
/probe crash-write
kill -KILL "$daemon"
wait "$daemon" || :
/probe crash-disconnected
exec 6>&-
umount /mnt
mount_ntfs rw "$NTFS_DEVICE"
test "$(cat /mnt/daemon-recovery)" = 'synced before daemon exit'
printf 'written after daemon exit\n' >>/mnt/daemon-recovery
sync -f /mnt
unmount_ntfs
mount_ntfs ro "$NTFS_DEVICE"
exec 5</mnt/seed.txt
umount -l /mnt
test "$(cat <&5)" = 'ReliefOS NTFS read fixture'
exec 5<&-
wait "$daemon"
/probe interrupts
if [[ $NTFS_DEVICE == /dev/vda ]]; then
    mount_ntfs rw "$NTFS_DEVICE"
    /probe full-volume
    unmount_ntfs
    mount_ntfs ro "$NTFS_DEVICE"
    /probe full-volume-remount
    unmount_ntfs
fi
