#!/bin/bash
# End-to-end testing RPR gate. Owns a disposable signing key, never a release key.
set -euo pipefail
source_root=$(realpath -e -- "$(dirname -- "$0")/../..")
if (( $# < 1 || $# > 2 )) || [[ -n ${2:-} && $2 != --with-rootfs ]]; then
    printf 'usage: %s ARCH_OUTPUT [--with-rootfs]\n' "$0" >&2
    exit 2
fi
output=$(realpath -e -- "$1")
scratch=$(mktemp -d /tmp/reliefos-rpr.XXXXXXXX)
trap 'gpgconf --homedir "$scratch" --kill gpg-agent; rm -rf -- "$scratch"' EXIT

export RPR_GNUPGHOME=$scratch
export RPR_SIGNING_FINGERPRINT

gpg --no-options --homedir "$scratch" --batch --pinentry-mode loopback --passphrase '' \
    --quick-generate-key 'ReliefOS disposable testing RPR' ed25519 sign 1d
RPR_SIGNING_FINGERPRINT=$(gpg --no-options --homedir "$scratch" --batch --with-colons --fingerprint | \
    awk -F: '$1 == "fpr" && !seen++ {print $10}')

before=()
shopt -s nullglob
before=("$output/rpr-testing"/*/)
make -C "$source_root" O="$output" arch-rpr-testing

# Select the newly generated snapshot, not any old local development output.
snapshot=
for candidate in "$output/rpr-testing"/*/; do
    seen=0
    for old in "${before[@]}"; do
        if [[ $candidate == "$old" ]]; then seen=1; break; fi
    done
    if (( !seen )); then
        [[ -z $snapshot ]]
        snapshot=${candidate%/}
    fi
done
[[ -n $snapshot ]]
recipe_id=$(sha256sum "$source_root/tools/build/arch-root.Dockerfile")
image=reliefos-arch-build:${recipe_id%% *}

# Seed an older local version without requiring a historical RPR snapshot or
# weakening signature policy. Neither the fixture nor the key joins the RPR.
fixture=$scratch/previous
mkdir -p "$fixture/root/etc" "$fixture/root/usr/bin" "$fixture/packages" \
    "$fixture/kernel/usr/lib/modules/previous" "$fixture/kernel-meta"
cat > "$fixture/root/.PKGINFO" <<'PKG'
pkgname = paru
pkgbase = paru
pkgver = 0.0.0-1
pkgdesc = Disposable RPR upgrade fixture
arch = x86_64
size = 1
backup = etc/paru.conf
PKG
printf '#!/bin/sh\necho "fixture paru v0.0.0"\n' > "$fixture/root/usr/bin/paru"
chmod 755 "$fixture/root/usr/bin/paru"
printf '# previous defaults\n' > "$fixture/root/etc/paru.conf"
old=$fixture/packages/paru-0.0.0-1-x86_64.pkg.tar.gz
tar -czf "$old" -C "$fixture/root" .PKGINFO etc usr
gpg --no-options --homedir "$scratch" --batch --local-user "$RPR_SIGNING_FINGERPRINT" --detach-sign "$old"
cat > "$fixture/kernel/.PKGINFO" <<'PKG'
pkgname = reliefos-kernel-previous
pkgbase = reliefos-kernel-previous
pkgver = 1-1
arch = x86_64
size = 16
PKG
cat > "$fixture/kernel-meta/.PKGINFO" <<'PKG'
pkgname = reliefos-kernel
pkgbase = reliefos-kernel
pkgver = 0-1
arch = x86_64
size = 0
depend = reliefos-kernel-previous=1-1
PKG
printf 'previous kernel\n' > "$fixture/kernel/usr/lib/modules/previous/kernel.sys"
tar -czf "$fixture/packages/reliefos-kernel-previous.pkg.tar.gz" -C "$fixture/kernel" .PKGINFO usr
tar -czf "$fixture/packages/reliefos-kernel-old.pkg.tar.gz" -C "$fixture/kernel-meta" .PKGINFO
for old in "$fixture/packages"/reliefos-kernel-*.pkg.tar.gz; do
    gpg --no-options --homedir "$scratch" --batch --local-user "$RPR_SIGNING_FINGERPRINT" --detach-sign "$old"
done

docker run --rm --pull=never --read-only --network none \
    --tmpfs /tmp:rw,exec,nosuid,nodev,mode=1777 --env HOME=/tmp \
    --mount "type=bind,src=$snapshot,dst=/rpr,readonly,bind-recursive=disabled" \
    --mount "type=bind,src=$fixture/packages,dst=/previous,readonly,bind-recursive=disabled" \
    --mount "type=bind,src=$source_root/tools/build/arch-rpr-trust.sh,dst=/rpr-trust.sh,readonly" \
    --mount "type=bind,src=$source_root/tests/integration/arch-rpr-pacman.sh,dst=/check.sh,readonly" \
    "$image" bash /check.sh "$RPR_SIGNING_FINGERPRINT"

# Exercise consecutive releases with the real signing and repo-add tools. The
# two metadata fixtures make the ordering independent of the checkout's own
# kernel package sequence, while the newer payload is the real build output.
history=$scratch/history
mkdir -p "$history/packages/arch" "$fixture/history-payload/usr/lib/modules/previous" \
    "$fixture/history-old-update" "$fixture/history-new-update" "$fixture/history-changed-update"
for package in libreliefos paru reliefos-filesystem; do
    packages=("$output"/packages/arch/"$package"-*.pkg.tar.zst)
    [[ ${#packages[@]} == 1 ]]
    cp -- "${packages[0]}" "$history/packages/arch/"
done
boot=$(<"$output/packages/arch/reliefos-boot-current")
cp -- "$output/packages/arch/$boot" "$history/packages/arch/"
printf '%s\n' "$boot" > "$history/packages/arch/reliefos-boot-current"
mapfile -t current_kernel < "$output/packages/arch/reliefos-kernel-current"
[[ ${#current_kernel[@]} == 2 ]]
new_payload=${current_kernel[0]}
new_name=${new_payload%-1-1-x86_64.pkg.tar.zst}
cp -- "$output/packages/arch/$new_payload" "$history/packages/arch/"
printf -v old_abi '%064d' 0
old_name=reliefos-kernel-previous-$old_abi
old_payload=$old_name-1-1-x86_64.pkg.tar.zst
old_update=reliefos-kernel-1.1-1-x86_64.pkg.tar.zst
new_update=reliefos-kernel-1.2-1-x86_64.pkg.tar.zst
cat > "$fixture/history-payload/.PKGINFO" <<PKG
pkgname = $old_name
pkgbase = $old_name
pkgver = 1-1
pkgdesc = Previous kernel fixture
arch = x86_64
size = 16
PKG
printf 'previous kernel\n' > "$fixture/history-payload/usr/lib/modules/previous/kernel.sys"
for version in old new; do
    if [[ $version == old ]]; then
        package_version=1.1-1
        dependency=$old_name
    else
        package_version=1.2-1
        dependency=$new_name
    fi
    cat > "$fixture/history-$version-update/.PKGINFO" <<PKG
pkgname = reliefos-kernel
pkgbase = reliefos-kernel
pkgver = $package_version
pkgdesc = Kernel update fixture
arch = x86_64
size = 0
depend = $dependency=1-1
PKG
done
cp -- "$fixture/history-new-update/.PKGINFO" "$fixture/history-changed-update/.PKGINFO"
printf 'different package contents\n' > "$fixture/history-changed-update/changed"
docker run --rm --pull=never --read-only --network none --user "$(id -u):$(id -g)" \
    --mount "type=bind,src=$fixture,dst=/fixture" "$image" bash -euc '
    tar --zstd -cf "/fixture/$1" -C /fixture/history-payload .PKGINFO usr
    tar --zstd -cf "/fixture/$2" -C /fixture/history-old-update .PKGINFO
    tar --zstd -cf "/fixture/$3" -C /fixture/history-new-update .PKGINFO
    tar --zstd -cf /fixture/changed.pkg.tar.zst -C /fixture/history-changed-update .PKGINFO changed
' -- "$old_payload" "$old_update" "$new_update"
cp -- "$fixture/$old_payload" "$fixture/$old_update" "$fixture/$new_update" "$history/packages/arch/"
history_pointer=$history/rpr-testing/current-$RPR_SIGNING_FINGERPRINT
publish_history() {
    bash "$source_root/tools/build/arch-rpr-sign.sh" "$source_root" "$history" "$image" "$(id -u):$(id -g)"
}
expect_history_failure() {
    local expected=$1
    if publish_history > "$scratch/history-error.log" 2>&1; then
        printf 'testing RPR: accepted invalid history: %s\n' "$expected" >&2
        exit 1
    fi
    grep -Fq "$expected" "$scratch/history-error.log" || { cat "$scratch/history-error.log" >&2; exit 1; }
    [[ $(<"$history_pointer") == "$published_id" ]]
}

printf '%s\n%s\n' "$old_payload" "$old_update" > "$history/packages/arch/reliefos-kernel-current"
publish_history
printf '%s\n%s\n' "$new_payload" "$new_update" > "$history/packages/arch/reliefos-kernel-current"
publish_history
published_id=$(<"$history_pointer")
history_snapshot=$history/rpr-testing/$published_id
cmp -- "$fixture/$old_payload" "$history_snapshot/$old_payload"
test -s "$history_snapshot/$old_payload.sig"
tar -tzf "$history_snapshot/reliefos-testing.db" > "$scratch/history-db"
grep -Fxq "$old_name-1-1/desc" "$scratch/history-db"
grep -Fxq "$new_name-1-1/desc" "$scratch/history-db"
publish_history
published_id=$(<"$history_pointer")

cp -- "$fixture/changed.pkg.tar.zst" "$history/packages/arch/$new_update"
expect_history_failure 'kernel update version has different contents'
cp -- "$fixture/$new_update" "$history/packages/arch/$new_update"
printf 'different package contents\n' >> "$history/packages/arch/$new_payload"
expect_history_failure 'kernel package identity has different contents'
cp -- "$output/packages/arch/$new_payload" "$history/packages/arch/$new_payload"
printf '%s\n%s\n' "$old_payload" "$old_update" > "$history/packages/arch/reliefos-kernel-current"
expect_history_failure 'kernel update version is older'
printf '%s\n%s\n' "$new_payload" "$new_update" > "$history/packages/arch/reliefos-kernel-current"
printf 'different boot package contents\n' >> "$history/packages/arch/$boot"
expect_history_failure 'boot package version has different contents'
cp -- "$output/packages/arch/$boot" "$history/packages/arch/$boot"
printf 'testing RPR: kernel history retained, repeated and rejected conflicting or older releases\n'

if [[ ${2:-} == --with-rootfs ]]; then
    RPR_SNAPSHOT=$snapshot make -C "$source_root" O="$output" arch-rootfs
    archive=$output/arch-rootfs/reliefos-systemd-rootfs.tar.zst
    test -s "$archive"
    docker run --rm --pull=never --log-driver=none --read-only --network none \
        --cap-drop=ALL --security-opt=no-new-privileges \
        --mount "type=bind,src=$archive,dst=/rootfs.tar.zst,readonly" \
        "$image" tar --zstd -tf /rootfs.tar.zst > "$scratch/members"
    for member in ./bin ./etc/os-release ./etc/machine-id ./sbin \
        ./usr/bin/init ./usr/bin/dracut ./usr/bin/reliefos-mkinitramfs ./usr/bin/reliefos-boot-preflight \
        ./usr/lib/dracut/dracut-functions.sh \
        ./usr/lib/systemd/systemd ./usr/lib/udev/hwdb.bin \
        ./var/lib/systemd/catalog/database ./var/lib/pacman/local/; do
        grep -Fxq "$member" "$scratch/members"
    done
    grep -Eq '^\./var/lib/pacman/local/dracut-[^/]+/desc$' "$scratch/members"
    grep -Eq '^\./var/lib/pacman/local/reliefos-boot-[^/]+/desc$' "$scratch/members"
    releases=("$output"/arch-kernel/stage/usr/lib/modules/*)
    [[ ${#releases[@]} == 1 && -d ${releases[0]} ]]
    release=${releases[0]##*/}
    update_entry=${current_kernel[1]%-x86_64.pkg.tar.zst}
    for member in "./usr/lib/modules/$release/kernel.sys" "./usr/lib/modules/$release/module.abi" \
        "./var/lib/pacman/local/$new_name-1-1/desc" "./var/lib/pacman/local/$update_entry/desc"; do
        grep -Fxq "$member" "$scratch/members" || {
            printf 'rootfs archive is missing %s\n' "$member" >&2
            exit 1
        }
    done
    for artifact in kernel.sys module.abi; do
        docker run --rm --pull=never --log-driver=none --read-only --network none \
            --cap-drop=ALL --security-opt=no-new-privileges \
            --mount "type=bind,src=$archive,dst=/rootfs.tar.zst,readonly" \
            "$image" tar --zstd -xOf /rootfs.tar.zst "./usr/lib/modules/$release/$artifact" > "$scratch/$artifact"
        cmp -- "${releases[0]}/$artifact" "$scratch/$artifact"
    done
    if grep -Eq '^\./((dev|proc|run|sys)/.+|etc/pacman\.d/gnupg(/|$)|var/lib/(dbus/machine-id|pacman/sync)(/|$)|var/cache/pacman/pkg/.+)' "$scratch/members"; then
        printf 'rootfs archive contains temporary mounts, bootstrap state or cached packages\n' >&2
        exit 1
    fi
fi
