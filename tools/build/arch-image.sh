#!/bin/bash
# Compose an Arch disk with private numeric ownership and no host mounts.
set -euo pipefail
source_root=$1
output=$2
image=$3
uid=$4
gid=$5
fail() { printf 'arch-image: %s\n' "$*" >&2; exit 1; }
desktop=${ARCH_DESKTOP:-icewm}
assembler=arch-image-build.sh
case $desktop in
    icewm) name=reliefos-systemd-rootfs.tar.zst ;;
    xfce|console) name=reliefos-systemd-rootfs-$desktop.tar.zst ;;
    installer)
        name=reliefos-systemd-rootfs-installer.tar.zst
        assembler=arch-installer-build.sh
        ;;
    *) fail 'ARCH_DESKTOP must be icewm, xfce, console or installer' ;;
esac
archive=$output/arch-rootfs/$name
[[ -d $output/arch-rootfs && ! -L $output/arch-rootfs && -s $archive && -f $archive && ! -L $archive ]] ||
    fail "missing rootfs archive; run make O=$output rootfs"
if [[ $desktop == installer ]]; then
    [[ -f $archive.rpr-snapshot && ! -L $archive.rpr-snapshot ]] ||
        fail 'missing installer rootfs snapshot record; reassemble the installer'
    snapshot=$(<"$archive.rpr-snapshot")
    [[ $snapshot =~ ^[a-f0-9]{64}$ ]] || fail 'invalid installer rootfs snapshot record'
fi
epoch=${SOURCE_DATE_EPOCH:-$(git -C "$source_root" show -s --format=%ct HEAD)}
[[ $epoch =~ ^[0-9]+$ ]] || fail 'SOURCE_DATE_EPOCH must be a nonnegative integer'
epoch=${epoch#"${epoch%%[!0]*}"}
epoch=${epoch:-0}
docker run --rm --pull=never --platform=linux/amd64 --read-only --network none \
    --cap-drop=ALL --cap-add=CHOWN --cap-add=DAC_OVERRIDE --cap-add=FOWNER \
    --cap-add=FSETID --cap-add=SETFCAP --cap-add=SYS_CHROOT --security-opt=no-new-privileges \
    --tmpfs /tmp:rw,nosuid,nodev,mode=1777 --env HOME=/tmp \
    --env "SOURCE_DATE_EPOCH=$epoch" --env "RELIEFOS_IMAGE_INSTANCE=${RELIEFOS_IMAGE_INSTANCE:-reliefos}" \
    --env "IMAGE_MIN_MIB=${IMAGE_MIN_MIB:-0}" \
    --mount "type=bind,src=$source_root,dst=/source,readonly,bind-recursive=disabled" \
    --mount "type=bind,src=$archive,dst=/rootfs.tar.zst,readonly" \
    --mount "type=bind,src=$output,dst=/reliefos-build,bind-recursive=disabled" \
    "$image" bash "/source/tools/build/$assembler" /source /reliefos-build "$uid" "$gid"
if [[ $desktop == installer ]]; then
    record=$(mktemp "$output/images/.installer-snapshot.XXXXXXXX")
    trap 'rm -f -- "$record"' EXIT
    printf '%s\n' "$snapshot" > "$record"
    mv -fT -- "$record" "$output/images/reliefos-installer.iso.rpr-snapshot"
fi
