#!/bin/bash
# Assemble the guest in a separate disposable Arch container. Only its tar
# stream reaches the build output; mounts and privileged writes stay inside.
set -euo pipefail
source_root=$1
output=$2
image=$3
security=$4
repo=rpr

fail() { printf 'arch-rootfs: %s\n' "$*" >&2; exit 1; }
desktop=${ARCH_DESKTOP:-icewm}
case $desktop in
    icewm) archive_name=reliefos-systemd-rootfs.tar.zst ;;
    xfce|console|installer) archive_name=reliefos-systemd-rootfs-$desktop.tar.zst ;;
    *) fail 'ARCH_DESKTOP must be icewm, xfce, console or installer' ;;
esac
fingerprint=${RPR_SIGNING_FINGERPRINT:-}
fingerprint=${fingerprint^^}
[[ $fingerprint =~ ^[0-9A-F]{40}$ ]] || fail 'set the pinned RPR_SIGNING_FINGERPRINT (40 hex digits)'
requested=${RPR_SNAPSHOT:?set the path to one signed testing snapshot in this O}
snapshot=$(realpath -e -- "$requested") || fail "snapshot does not exist: $requested"
[[ $snapshot == "$output/rpr-testing/${snapshot##*/}" && ${snapshot##*/} =~ ^[a-f0-9]{64}$ && -d $snapshot ]] ||
    fail 'expected a snapshot below rpr-testing in this Arch output'
for member in "$repo.gpg" "$repo.db" "$repo.db.sig"; do
    [[ -s $snapshot/$member && ! -L $snapshot/$member ]] || fail "missing regular snapshot file: $member"
done
repository_url=${RPR_SERVER_URL:-}
if [[ -z $repository_url ]]; then
    config=$(sh "$source_root/tools/build/rpr-config.sh" "$output/.config") || fail 'cannot read CONFIG_RPR_BASE_URL'
    repository_url=${config%%$'\n'*}
    repository_url=${repository_url#RPR_BASE_URL=}
fi
case $repository_url in
    http://?*|https://?*) ;;
    *) fail 'RPR_SERVER_URL must be an HTTP or HTTPS repository URL' ;;
esac
case $repository_url in
    *[[:space:]\\\"\'\#]*) fail 'RPR_SERVER_URL contains invalid characters' ;;
esac
repository_url=${repository_url%/}

artifacts=$output/arch-rootfs
[[ ! -L $artifacts ]] || fail 'refusing a symlinked rootfs output directory'
mkdir -p -- "$artifacts"
pending=$(mktemp "$artifacts/.rootfs.XXXXXXXX")
trap 'rm -f -- "$pending"' EXIT

# Mounting private proc/sysfs/tmpfs requires SYS_ADMIN. An active Docker
# AppArmor default profile denies these mounts even with the capability.
options=()
if [[ $security == *name=apparmor* ]]; then options+=(--security-opt=apparmor=unconfined); fi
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
    --mount "type=bind,src=$source_root/tools/build/arch-systemd-stamps.sh,dst=/systemd-stamps.sh,readonly" \
    --mount "type=bind,src=$source_root/tools/build/arch-rootfs-install.sh,dst=/rootfs-install.sh,readonly" \
    "$image" bash /rootfs-install.sh "$fingerprint" "$desktop" "$repository_url" > "$pending"
[[ -s $pending ]] || fail 'assembler produced an empty archive'
archive=$artifacts/$archive_name
chmod 644 -- "$pending"
mv -fT -- "$pending" "$archive"
printf 'arch-rootfs: %s\n' "$archive"
