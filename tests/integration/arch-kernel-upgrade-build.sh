#!/bin/bash
# Build a second signed kernel generation for the real-disk upgrade gate.
set -euo pipefail
source_root=$(realpath -e -- "$(dirname -- "$0")/../..")
if (( $# < 1 || $# > 2 )) || [[ $# == 2 && $2 != --parallel-firmwares ]]; then
    printf 'usage: %s ARCH_OUTPUT [--parallel-firmwares]\n' "$0" >&2
    exit 2
fi
output=$(realpath -e -- "$1")
shift
[[ -f $output/.reliefos-arch-root && -f $output/images/reliefos.raw ]]
mkdir -p -- "$output/ci/arch-kernel-upgrade"
evidence=$(mktemp -d "$output/ci/arch-kernel-upgrade/run.XXXXXXXX")
printf 'arch-kernel-upgrade: evidence %s\n' "$evidence"
grep -Fxq CONFIG_VIRTIO_BLK=y "$output/reliefnt/.config"
mapfile -t current < "$output/packages/arch/reliefos-kernel-current"
[[ ${#current[@]} == 2 && ${current[1]} =~ ^reliefos-kernel-1\.([1-9][0-9]*)-1-x86_64\.pkg\.tar\.zst$ ]]
sequence=${BASH_REMATCH[1]}
old_releases=("$output"/arch-kernel/stage/usr/lib/modules/*)
[[ ${#old_releases[@]} == 1 && -d ${old_releases[0]} ]]
old_release=${old_releases[0]##*/}
work=$(mktemp -d "${output%/*}/.arch-kernel-upgrade.XXXXXXXX")
key_home=
cleanup() {
    if [[ -n $key_home ]]; then
        gpgconf --homedir "$key_home" --kill all || true
        rm -rf -- "$key_home"
    fi
    rm -rf -- "$work"
}
trap cleanup EXIT
key_home=$(mktemp -d "${TMPDIR:-/tmp}/reliefos-upgrade-signing.XXXXXXXX")
export RPR_GNUPGHOME=$key_home RPR_SIGNING_FINGERPRINT
gpg --no-options --homedir "$key_home" --batch --pinentry-mode loopback --passphrase '' \
    --quick-generate-key 'ReliefOS disposable kernel upgrade' ed25519 sign 1d
RPR_SIGNING_FINGERPRINT=$(gpg --no-options --homedir "$key_home" --batch --with-colons --fingerprint |
    awk -F: '$1 == "fpr" && !seen++ {print $10}')

# Both containers use /reliefos-build, preserving native dependency records.
# Exclude the large immutable disk and rootfs, along with old test evidence.
shopt -s dotglob nullglob
for path in "$output"/*; do
    case ${path##*/} in images|arch-rootfs|ci|rpr-testing|.build-lock) continue ;; esac
    cp -a --reflink=auto -- "$path" "$work/"
done
make -C "$source_root" O="$output" arch-rpr-testing
pointer=current-$RPR_SIGNING_FINGERPRINT
snapshot=$(<"$output/rpr-testing/$pointer")
mkdir -- "$work/rpr-testing"
cp -a --reflink=auto -- "$output/rpr-testing/$snapshot" "$output/rpr-testing/$pointer" "$work/rpr-testing/"
sed -i 's/^CONFIG_VIRTIO_BLK=y$/CONFIG_VIRTIO_BLK=m/' "$work/reliefnt/.config"
RELIEFOS_KERNEL_PACKAGE_SEQUENCE=$((sequence + 1)) make -C "$source_root" O="$work" arch-kernel
make -C "$source_root" O="$work" arch-rpr-testing
snapshot=$(<"$work/rpr-testing/$pointer")
new_releases=("$work"/arch-kernel/stage/usr/lib/modules/*)
[[ ${#new_releases[@]} == 1 && -d ${new_releases[0]} ]]
new_release=${new_releases[0]##*/}
[[ $new_release != "$old_release" ]]
test -s "$work/arch-kernel/stage/usr/lib/modules/$new_release/kernel/drivers/storage/virtio_blk/virtio_blk.ko"
python3 "$source_root/tools/test_arch_kernel_upgrade_qemu.py" \
    --disk "$output/images/reliefos.raw" --snapshot "$work/rpr-testing/$snapshot" \
    --fingerprint "$RPR_SIGNING_FINGERPRINT" --old-release "$old_release" --new-release "$new_release" \
    --timeout 600 --output "$evidence/boot" "$@"
