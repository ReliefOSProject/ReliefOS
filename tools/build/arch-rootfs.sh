#!/bin/bash
# Assemble the guest in a separate disposable Arch container. Only its tar
# stream reaches the build output; mounts and privileged writes stay inside.
set -euo pipefail
source_root=$1
output=$2
image=$3
security=$4

fail() { printf 'arch-rootfs: %s\n' "$*" >&2; exit 1; }
desktop=${ARCH_DESKTOP:-icewm}
case $desktop in
    icewm) archive_name=reliefos-systemd-rootfs.tar.zst ;;
    xfce|console|installer) archive_name=reliefos-systemd-rootfs-$desktop.tar.zst ;;
    *) fail 'ARCH_DESKTOP must be icewm, xfce, console or installer' ;;
esac
# shellcheck source=/dev/null
source "$source_root/tools/build/arch-rpr-selection.sh"
snapshot='' fingerprint=''
reliefos_rpr_selection "$output" || fail 'select a signed snapshot and its pinned fingerprint'
repository_url=${RPR_SERVER_URL:-$(<"$source_root/packages/arch/reliefos-keyring/production-url")}
case $repository_url in
    http://?*|https://?*) ;;
    *) fail 'set RPR_SERVER_URL to the guest-visible HTTP or HTTPS repository directory' ;;
esac
case $repository_url in
    *[[:space:]\\\"\'\#]*) fail 'RPR_SERVER_URL contains invalid characters' ;;
esac
repository_url=${repository_url%/}

artifacts=$output/arch-rootfs
[[ ! -L $artifacts ]] || fail 'refusing a symlinked rootfs output directory'
mkdir -p -- "$artifacts"
pending=$(mktemp "$artifacts/.rootfs.XXXXXXXX")
trap 'rm -f -- "$pending" "$pending.snapshot"' EXIT

# Mounting private proc/sysfs/tmpfs requires SYS_ADMIN. An active Docker
# AppArmor default profile denies these mounts even with the capability.
options=()
if [[ $security == *name=apparmor* ]]; then options+=(--security-opt=apparmor=unconfined); fi
if [[ $desktop == installer ]]; then
    revision=$(git -C "$source_root" rev-parse HEAD)
    epoch=${SOURCE_DATE_EPOCH:-$(git -C "$source_root" show -s --format=%ct HEAD)}
    options+=(
        --env "RELIEFOS_LIVE_REVISION=$revision" --env "SOURCE_DATE_EPOCH=$epoch"
        --mount "type=bind,src=$source_root/system/installer,dst=/source/system/installer,readonly,bind-recursive=disabled"
        --mount "type=bind,src=$source_root/system/plymouth,dst=/source/system/plymouth,readonly,bind-recursive=disabled"
        --mount "type=bind,src=$source_root/logo.png,dst=/source/logo.png,readonly"
        --mount "type=bind,src=$source_root/tools/build/install-plymouth-theme.sh,dst=/source/tools/build/install-plymouth-theme.sh,readonly"
        --mount "type=bind,src=$source_root/tools/build/arch-live-initramfs.sh,dst=/source/tools/build/arch-live-initramfs.sh,readonly"
        --mount "type=bind,src=$output/host/bin/reliefos-ventoy-media,dst=/ventoy-media,readonly"
    )
fi
# The archive is binary and can exceed the space available to Docker logs.
docker run --rm --pull=never --log-driver=none --platform=linux/amd64 --read-only --network bridge \
    --cap-drop=ALL --cap-add=CHOWN --cap-add=DAC_OVERRIDE --cap-add=FOWNER \
    --cap-add=FSETID --cap-add=SETUID --cap-add=SETGID --cap-add=SETFCAP \
    --cap-add=SYS_CHROOT --cap-add=SYS_ADMIN --cap-add=MKNOD \
    --security-opt=no-new-privileges "${options[@]}" \
    --tmpfs /tmp:rw,exec,nosuid,nodev,mode=1777,size=4g --env HOME=/tmp \
    --mount "type=bind,src=$snapshot,dst=/rpr,readonly,bind-recursive=disabled" \
    --mount "type=bind,src=$source_root/tools/build/arch-rpr-trust.sh,dst=/rpr-trust.sh,readonly" \
    --mount "type=bind,src=$source_root/tools/build/arch-guest-packages.sh,dst=/guest-packages.sh,readonly" \
    --mount "type=bind,src=$source_root/tools/build/arch-applications.list,dst=/arch-applications.list,readonly" \
    --mount "type=bind,src=$source_root/packages/arch/reliefos-filesystem/mirrorlist,dst=/guest-mirrorlist,readonly" \
    --mount "type=bind,src=$source_root/packages/arch/reliefos-keyring,dst=/guest-keyring,readonly,bind-recursive=disabled" \
    --mount "type=bind,src=$source_root/tools/build/arch-systemd-stamps.sh,dst=/systemd-stamps.sh,readonly" \
    --mount "type=bind,src=$source_root/tools/build/arch-rootfs-install.sh,dst=/rootfs-install.sh,readonly" \
    "$image" bash /rootfs-install.sh "$fingerprint" "$desktop" "$repository_url" > "$pending"
[[ -s $pending ]] || fail 'assembler produced an empty archive'
archive=$artifacts/$archive_name
chmod 644 -- "$pending"
printf '%s\n' "${snapshot##*/}" > "$pending.snapshot"
mv -fT -- "$pending" "$archive"
mv -fT -- "$pending.snapshot" "$archive.rpr-snapshot"
printf 'arch-rootfs: %s\n' "$archive"
