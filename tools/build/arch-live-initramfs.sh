#!/bin/bash
# Build the live initrd with the same distribution tools as installed systems.
set -euo pipefail
source_root=$1 root=$2 archive=$3
release=$(< "$root/usr/lib/reliefos/kernel/current-release")
[[ $release =~ ^[a-zA-Z0-9][a-zA-Z0-9._+-]*$ ]]
module=$root/usr/lib/dracut/modules.d/90reliefos-live
stage=/tmp/reliefos-live.cpio
mkdir -- "$module"
trap 'rm -rf -- "$module"; rm -f -- "$root$stage"' EXIT
install -m755 "$source_root/system/installer/90reliefos-live/"{module-setup.sh,live-root} "$module/"
install -m644 "$source_root/system/installer/90reliefos-live/reliefos-live-root.service" "$module/"
chroot "$root" /usr/bin/dracut --force --kver "$release" --tmpdir /tmp \
    --no-hostonly --no-hostonly-cmdline --no-early-microcode --no-compress --reproducible \
    --add 'systemd systemd-initrd dracut-systemd simpledrm plymouth reliefos-live' "$stage"
members=$(cpio --quiet -it < "$root$stage")
for path in init usr/bin/pv usr/lib/systemd/systemd usr/lib/plymouth/renderers/drm.so \
    usr/lib/systemd/system/{plymouth-start,plymouth-switch-root,reliefos-live-root}.service \
    usr/share/plymouth/themes/reliefos/{reliefos.script,logo.png,progress.png}; do
    grep -Fxq "$path" <<< "$members" || { printf 'Missing initrd file %s\n' "$path" >&2; exit 1; }
done
if grep -Fxq CONFIG_IWLWIFI=y "$root/usr/lib/modules/$release/config"; then
    grep -Eq '^usr/lib/firmware/iwlwifi-9000-pu-b0-jf-b0-46\.ucode(\.zst)?$' <<< "$members" ||
        { printf 'Missing early Intel AC 9462 firmware\n' >&2; exit 1; }
fi
mv -- "$root$stage" "$archive"
