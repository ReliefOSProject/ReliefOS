#!/bin/bash
# End-to-end testing RPR gate. Owns a disposable signing key, never a release key.
set -euo pipefail
source_root=$(realpath -e -- "$(dirname -- "$0")/../..")
if (( $# < 1 || $# > 2 )) || [[ -n ${2:-} && $2 != --with-rootfs && $2 != --filesystem-only ]]; then
    printf 'usage: %s ARCH_OUTPUT [--with-rootfs|--filesystem-only]\n' "$0" >&2
    exit 2
fi
output=$(realpath -e -- "$1")
# This small gate needs only an existing Arch image, with no fetch or kernel build.
if [[ ${2:-} == --filesystem-only ]]; then
    recipe_id=$(sha256sum "$source_root/tools/build/arch-root.Dockerfile")
    image=${ARCH_TEST_IMAGE:-reliefos-arch-build:${recipe_id%% *}}
    epoch=${SOURCE_DATE_EPOCH:-$(git -c core.commitGraph=false -C "$source_root" show -s --format=%ct HEAD)}
    docker run --rm -i --pull=never --read-only --network none \
        --cap-drop=ALL --security-opt=no-new-privileges \
        --user "$(id -u):$(id -g)" --env HOME=/tmp \
        --env SOURCE_DATE_EPOCH="$epoch" \
        --tmpfs /tmp:rw,exec,nosuid,nodev,mode=1777 \
        --mount "type=bind,src=$source_root,dst=/source,readonly,bind-recursive=disabled" \
        --mount "type=bind,src=$output,dst=/output,bind-recursive=disabled" \
        "$image" bash -s <<'CHECK'
set -euo pipefail
work=$(mktemp -d /output/filesystem-check.XXXXXXXX)
trap 'rm -rf -- "$work"' EXIT
packages=$work/packages/arch
mkdir -p "$packages"
printf 'previous package\n' > "$packages/reliefos-filesystem-0-1-any.pkg.tar.zst"
printf 'previous signature\n' > "$packages/reliefos-filesystem-0-1-any.pkg.tar.zst.sig"
printf 'unrelated package\n' > "$packages/paru-0-1-x86_64.pkg.tar.zst"
bash /source/tools/build/arch-filesystem.sh /source "$work"
shopt -s nullglob
archives=("$packages"/reliefos-filesystem-*-any.pkg.tar.zst)
[[ ${#archives[@]} == 1 ]] || {
    printf 'filesystem gate: expected one published archive, found %s\n' "${#archives[@]}" >&2
    exit 1
}
[[ ! -e $packages/reliefos-filesystem-0-1-any.pkg.tar.zst.sig ]]
grep -Fxq 'unrelated package' "$packages/paru-0-1-x86_64.pkg.tar.zst"
# Keep the gate's publication evidence in its log after removing the fixture.
printf 'filesystem gate: one archive, old signature removed, unrelated package retained\n'
bsdtar -xOf "${archives[0]}" .PKGINFO > "$work/metadata"
grep -Fxq 'depend = filesystem' "$work/metadata"
grep -Fxq 'depend = systemd' "$work/metadata"
grep -Fxq 'depend = paru' "$work/metadata"
bsdtar -xOf "${archives[0]}" usr/share/reliefos/pacman/mirrorlist > "$work/mirrorlist"
printf '[options]\nArchitecture = x86_64\n[core]\nInclude = %s\n' "$work/mirrorlist" > "$work/pacman.conf"
mapfile -t mirrors < <(pacman-conf --config "$work/pacman.conf" --repo core Server)
[[ ${mirrors[0]} == https://mirrors.tuna.tsinghua.edu.cn/archlinux/core/os/x86_64 &&
   ${mirrors[1]} == https://geo.mirror.pkgbuild.com/core/os/x86_64 ]]
bsdtar -xOf "${archives[0]}" usr/bin/reliefos-update > "$work/reliefos-update"
sh "$work/reliefos-update" --help | grep -F 'Usage: reliefos-update'
bsdtar -xOf "${archives[0]}" usr/lib/systemd/network/89-reliefos-wired.network > "$work/wired.network"
for setting in '[Match]' 'Kind=!*' 'Type=ether' '[Network]' 'DHCP=yes' 'IPv6AcceptRA=yes'; do
    grep -Fxq "$setting" "$work/wired.network"
done
bsdtar -tf "${archives[0]}" > "$work/members"
if grep -Ex 'etc/(resolv\.conf|pacman\.d/mirrorlist)' "$work/members"; then
    echo 'filesystem overlay claimed an Arch-owned configuration file' >&2
    exit 1
fi
# A failing packager can leave partial bytes in PKGDEST. Preserve the published
# archive and signature while discarding only that failed staging directory.
printf 'published signature\n' > "${archives[0]}.sig"
sha256sum "${archives[0]}" "${archives[0]}.sig" > "$work/published.sha256"
mkdir "$work/bin"
cat > "$work/bin/makepkg" <<'FAIL'
#!/bin/bash
for argument in "$@"; do
    if [[ $argument == PKGDEST=* ]]; then
        printf 'incomplete package\n' > "${argument#PKGDEST=}/reliefos-filesystem-broken-any.pkg.tar.zst"
    fi
done
exit 73
FAIL
chmod +x "$work/bin/makepkg"
status=0
PATH="$work/bin:$PATH" bash /source/tools/build/arch-filesystem.sh /source "$work" || status=$?
[[ $status == 73 ]]
printf 'filesystem gate: makepkg failure exit=%s\n' "$status"
sha256sum --check "$work/published.sha256"
pending=("$packages"/.reliefos-filesystem.*)
[[ ${#pending[@]} == 0 ]]
rm -- "$work/bin/makepkg"
cat > "$work/bin/mv" <<'FAIL'
#!/bin/bash
if [[ ${@: -1} == "$FAIL_PUBLISH_TARGET" ]]; then
    exit 74
fi
exec /usr/bin/mv "$@"
FAIL
chmod +x "$work/bin/mv"
status=0
PATH="$work/bin:$PATH" FAIL_PUBLISH_TARGET="${archives[0]}" \
    bash /source/tools/build/arch-filesystem.sh /source "$work" || status=$?
[[ $status == 74 ]]
printf 'filesystem gate: rename failure exit=%s\n' "$status"
sha256sum --check "$work/published.sha256"
pending=("$packages"/.reliefos-filesystem.*)
[[ ${#pending[@]} == 0 ]]
bash /source/tools/build/arch-filesystem.sh /source "$work"
[[ ! -e ${archives[0]}.sig ]]
archives=("$packages"/reliefos-filesystem-*-any.pkg.tar.zst)
[[ ${#archives[@]} == 1 ]]
printf 'filesystem gate: defaults, dependencies, publication and failure rollback passed\n'
CHECK
    exit
fi
# The full RPR gate also checks repeated publication in the same output.
bash "$source_root/tests/integration/arch-rpr-testing.sh" "$output" --filesystem-only
scratch=$(mktemp -d "${TMPDIR:-/tmp}/reliefos-rpr.XXXXXXXX")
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
[[ $(<"$snapshot/source-commit") == "$(git -C "$source_root" rev-parse HEAD)" ]]
grep -Eq '^[0-9a-f]{64}  \./source-commit$' "$snapshot/SHA256SUMS"
recipe_id=$(sha256sum "$source_root/tools/build/arch-root.Dockerfile")
image=reliefos-arch-build:${recipe_id%% *}

# Seed an older local version without requiring a historical RPR snapshot or
# weakening signature policy. Neither the fixture nor the key joins the RPR.
fixture=$scratch/previous
mkdir -p "$fixture/root/etc" "$fixture/root/usr/bin" "$fixture/packages" \
    "$fixture/runtime" "$fixture/boot/usr/bin" \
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
tar --owner=0 --group=0 --numeric-owner -czf "$old" -C "$fixture/root" .PKGINFO etc usr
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
printf 'previous kernel\n' > "$fixture/kernel/usr/lib/modules/previous/rntImage"
tar --owner=0 --group=0 --numeric-owner -czf "$fixture/packages/reliefos-kernel-previous.pkg.tar.gz" -C "$fixture/kernel" .PKGINFO usr
tar --owner=0 --group=0 --numeric-owner -czf "$fixture/packages/reliefos-kernel-old.pkg.tar.gz" -C "$fixture/kernel-meta" .PKGINFO
for old in "$fixture/packages"/reliefos-kernel-*.pkg.tar.gz; do
    gpg --no-options --homedir "$scratch" --batch --local-user "$RPR_SIGNING_FINGERPRINT" --detach-sign "$old"
done
cat > "$fixture/runtime/.PKGINFO" <<'PKG'
pkgname = libreliefos
pkgbase = libreliefos
pkgver = 5.3.4-1
arch = x86_64
size = 0
PKG
cat > "$fixture/boot/.PKGINFO" <<'PKG'
pkgname = reliefos-boot
pkgbase = reliefos-boot
pkgver = 0-1
arch = any
size = 10
PKG
printf 'old boot\n' > "$fixture/boot/usr/bin/reliefos-mkinitramfs"
tar --owner=0 --group=0 --numeric-owner -czf "$fixture/packages/libreliefos-5.3.4-1-x86_64.pkg.tar.gz" -C "$fixture/runtime" .PKGINFO
tar --owner=0 --group=0 --numeric-owner -czf "$fixture/packages/reliefos-boot-0-1-any.pkg.tar.gz" -C "$fixture/boot" .PKGINFO usr
for old in "$fixture/packages"/libreliefos-*.pkg.tar.gz "$fixture/packages"/reliefos-boot-*.pkg.tar.gz; do
    gpg --no-options --homedir "$scratch" --batch --local-user "$RPR_SIGNING_FINGERPRINT" --detach-sign "$old"
done

docker run --rm --pull=never --read-only --network none \
    --tmpfs /tmp:rw,exec,nosuid,nodev,mode=1777 --env HOME=/tmp \
    --mount "type=bind,src=$snapshot,dst=/rpr,readonly,bind-recursive=disabled" \
    --mount "type=bind,src=$fixture/packages,dst=/previous,readonly,bind-recursive=disabled" \
    --mount "type=bind,src=$source_root/tools/build/arch-rpr-trust.sh,dst=/rpr-trust.sh,readonly" \
    --mount "type=bind,src=$source_root/tests/integration/arch-rpr-pacman.sh,dst=/check.sh,readonly" \
    --mount "type=bind,src=$source_root/third_party/xj380layer/tests/entry.S,dst=/xj380-entry.S,readonly" \
    "$image" bash /check.sh "$RPR_SIGNING_FINGERPRINT"

# Exercise consecutive releases with the real signing and repo-add tools. The
# two metadata fixtures make the ordering independent of the checkout's own
# kernel package sequence, while the newer payload is the real build output.
history=$scratch/history
# shellcheck source=/dev/null
source "$source_root/tools/build/arch-guest-packages.sh"
declare -a application_packages=() glibc_only_packages=()
reliefos_application_packages
app_packages=("${application_packages[@]}" reliefos-ntfs)
declare -A glibc_only
for package in "${glibc_only_packages[@]}"; do glibc_only[$package]=1; done
glibc_only[reliefos-ntfs]=1
mkdir -p "$history/packages/arch" "$fixture/history-payload/usr/lib/modules/previous" \
    "$fixture/history-boot" "$fixture/history-incompatible-boot" \
    "$fixture/history-unconstrained-boot" "$fixture/history-wrong-arch-boot" \
    "$fixture/history-old-update" "$fixture/history-new-update" "$fixture/history-changed-update" \
    "$fixture/rebuilt"
fixed_archives=()
for package in paru reliefos-filesystem reliefos-st reliefos-desktop xf86-video-fbdev xf86-input-evdev xf86-input-libinput; do
    packages=("$output"/packages/arch/"$package"-*.pkg.tar.zst)
    [[ ${#packages[@]} == 1 ]]
    cp -- "${packages[0]}" "$history/packages/arch/"
    fixed_archives+=("${packages[0]##*/}")
done
for package in "${app_packages[@]}"; do
    archive=$(<"$output/packages/arch/$package-current")
    cp -- "$output/packages/arch/$archive" "$history/packages/arch/"
    printf '%s\n' "$archive" > "$history/packages/arch/$package-current"
    mkdir -p "$fixture/history-$package"
    dependency='libreliefos>=5.3.4-1'
    if [[ ${glibc_only[$package]:-} == 1 ]]; then dependency=glibc; fi
    cat > "$fixture/history-$package/.PKGINFO" <<PKG
pkgname = $package
pkgbase = $package
pkgver = 5.3.4-1
arch = x86_64
size = 0
depend = $dependency
PKG
done
runtime=$(<"$output/packages/arch/libreliefos-current")
cp -- "$output/packages/arch/$runtime" "$history/packages/arch/"
printf '%s\n' "$runtime" > "$history/packages/arch/libreliefos-current"
boot=$(<"$output/packages/arch/reliefos-boot-current")
cp -- "$output/packages/arch/$boot" "$history/packages/arch/"
old_boot=reliefos-boot-1.1-1-any.pkg.tar.zst
old_runtime=libreliefos-5.3.4-1-x86_64.pkg.tar.zst
incompatible_boot=reliefos-boot-1.999999999-1-x86_64.pkg.tar.zst
unconstrained_boot=reliefos-boot-1.999999998-1-x86_64.pkg.tar.zst
wrong_arch_boot=reliefos-boot-1.999999997-1-x86_64.pkg.tar.zst
sed 's/pkgver = 0-1/pkgver = 1.1-1/' "$fixture/boot/.PKGINFO" > "$fixture/history-boot/.PKGINFO"
cat > "$fixture/history-incompatible-boot/.PKGINFO" <<'PKG'
pkgname = reliefos-boot
pkgbase = reliefos-boot
pkgver = 1.999999999-1
arch = x86_64
size = 0
depend = libreliefos>=9999-1
PKG
sed -e 's/pkgver = 1.999999999-1/pkgver = 1.999999998-1/' \
    -e '/^depend = libreliefos/d' "$fixture/history-incompatible-boot/.PKGINFO" > "$fixture/history-unconstrained-boot/.PKGINFO"
sed -e 's/pkgver = 1.999999999-1/pkgver = 1.999999997-1/' \
    -e 's/arch = x86_64/arch = any/' "$fixture/history-incompatible-boot/.PKGINFO" > "$fixture/history-wrong-arch-boot/.PKGINFO"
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
printf 'previous kernel\n' > "$fixture/history-payload/usr/lib/modules/previous/rntImage"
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
    --mount "type=bind,src=$history/packages/arch,dst=/archives,readonly" \
    --env "RPR_FIXED_ARCHIVES=${fixed_archives[*]}" \
    --env "RPR_KERNEL_PAYLOAD=$new_payload" \
    --mount "type=bind,src=$fixture,dst=/fixture" "$image" bash -euc '
    set -o pipefail
    read -r -a fixed_archives <<< "$RPR_FIXED_ARCHIVES"
    for archive in "${fixed_archives[@]}"; do
        original=/archives/$archive
        rebuilt=/fixture/rebuilt/$archive
        zstd -qdc -- "$original" | zstd -q -1 --no-check -c > "$rebuilt"
        if cmp -s -- "$original" "$rebuilt"; then
            zstd -qdc -- "$original" | zstd -q -1 --check -c > "$rebuilt"
        fi
        ! cmp -s -- "$original" "$rebuilt"
    done
    zstd -qdc -- "/archives/$RPR_KERNEL_PAYLOAD" > /fixture/changed-kernel.pkg.tar
    tar -rf /fixture/changed-kernel.pkg.tar -C /fixture/history-changed-update changed
    zstd -q --rm /fixture/changed-kernel.pkg.tar
    tar --zstd -cf "/fixture/$1" -C /fixture/history-payload .PKGINFO usr
    tar --zstd -cf "/fixture/$2" -C /fixture/history-old-update .PKGINFO
    tar --zstd -cf "/fixture/$3" -C /fixture/history-new-update .PKGINFO
    tar --zstd -cf /fixture/changed.pkg.tar.zst -C /fixture/history-changed-update .PKGINFO changed
    tar --zstd -cf "/fixture/$4" -C /fixture/history-boot .PKGINFO
    tar --zstd -cf "/fixture/$5" -C /fixture/runtime .PKGINFO
    tar --zstd -cf "/fixture/$6" -C /fixture/history-incompatible-boot .PKGINFO
    tar --zstd -cf "/fixture/$7" -C /fixture/history-unconstrained-boot .PKGINFO
    tar --zstd -cf "/fixture/$8" -C /fixture/history-wrong-arch-boot .PKGINFO
    shift 8
    for package in "$@"; do
        tar --zstd -cf "/fixture/$package-5.3.4-1-x86_64.pkg.tar.zst" -C "/fixture/history-$package" .PKGINFO
    done
' -- "$old_payload" "$old_update" "$new_update" "$old_boot" "$old_runtime" "$incompatible_boot" \
    "$unconstrained_boot" "$wrong_arch_boot" "${app_packages[@]}"
cp -- "$fixture/$old_payload" "$fixture/$old_update" "$fixture/$new_update" "$history/packages/arch/"
cp -- "$fixture/$old_boot" "$fixture/$old_runtime" "$fixture/$incompatible_boot" \
    "$fixture/$unconstrained_boot" "$fixture/$wrong_arch_boot" "$history/packages/arch/"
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
printf '%s\n' "$old_boot" > "$history/packages/arch/reliefos-boot-current"
printf '%s\n' "$old_runtime" > "$history/packages/arch/libreliefos-current"
for package in "${app_packages[@]}"; do
    old_app=$package-5.3.4-1-x86_64.pkg.tar.zst
    cp -- "$fixture/$old_app" "$history/packages/arch/"
    printf '%s\n' "$old_app" > "$history/packages/arch/$package-current"
done
publish_history
previous_snapshot=$history/rpr-testing/$(<"$history_pointer")
# A rebuild can change the archive bytes without changing the package version.
cp -- "$fixture"/rebuilt/*.pkg.tar.zst "$history/packages/arch/"
printf '%s\n%s\n' "$new_payload" "$new_update" > "$history/packages/arch/reliefos-kernel-current"
printf '%s\n' "$boot" > "$history/packages/arch/reliefos-boot-current"
printf '%s\n' "$runtime" > "$history/packages/arch/libreliefos-current"
for package in "${app_packages[@]}"; do
    cp -- "$output/packages/arch/$package-current" "$history/packages/arch/$package-current"
done
publish_history
published_id=$(<"$history_pointer")
history_snapshot=$history/rpr-testing/$published_id
mkdir -p -- "$history/ci" "$history/pages"
printf '%s\n' "${previous_snapshot##*/}" > "$history/ci/previous-rpr"
cp -al -- "$history_snapshot" "$history/pages/rpr"
bash "$source_root/scripts/ci/restore-rpr.sh" retain "$history"
for archive in "${fixed_archives[@]}"; do
    cmp -- "$previous_snapshot/$archive" "$history/pages/rpr/$archive"
done
cmp -- "$fixture/$old_payload" "$history_snapshot/$old_payload"
test -s "$history_snapshot/$old_payload.sig"
tar -tzf "$history_snapshot/rpr.db" > "$scratch/history-db"
grep -Fxq "$old_name-1-1/desc" "$scratch/history-db"
grep -Fxq "$new_name-1-1/desc" "$scratch/history-db"
publish_history
published_id=$(<"$history_pointer")

cp -- "$fixture/changed.pkg.tar.zst" "$history/packages/arch/$new_update"
expect_history_failure 'kernel update version has different contents'
cp -- "$fixture/$new_update" "$history/packages/arch/$new_update"
cp -- "$fixture/changed-kernel.pkg.tar.zst" "$history/packages/arch/$new_payload"
expect_history_failure 'kernel package identity has different contents'
printf 'damaged package contents\n' >> "$history/packages/arch/$new_payload"
expect_history_failure 'cannot read rebuilt kernel package'
cp -- "$output/packages/arch/$new_payload" "$history/packages/arch/$new_payload"
printf '%s\n%s\n' "$old_payload" "$old_update" > "$history/packages/arch/reliefos-kernel-current"
expect_history_failure 'kernel update version is older'
printf '%s\n%s\n' "$new_payload" "$new_update" > "$history/packages/arch/reliefos-kernel-current"
printf 'different boot package contents\n' >> "$history/packages/arch/$boot"
expect_history_failure 'boot package version has different contents'
cp -- "$output/packages/arch/$boot" "$history/packages/arch/$boot"
printf '%s\n' "$old_boot" > "$history/packages/arch/reliefos-boot-current"
expect_history_failure 'boot package version is older'
printf '%s\n' "$boot" > "$history/packages/arch/reliefos-boot-current"
printf 'different runtime package contents\n' >> "$history/packages/arch/$runtime"
expect_history_failure 'runtime package version has different contents'
cp -- "$output/packages/arch/$runtime" "$history/packages/arch/$runtime"
printf '%s\n' "$old_runtime" > "$history/packages/arch/libreliefos-current"
expect_history_failure 'runtime package version is older'
printf '%s\n' "$runtime" > "$history/packages/arch/libreliefos-current"
printf '%s\n' "$incompatible_boot" > "$history/packages/arch/reliefos-boot-current"
expect_history_failure 'boot package requires a newer runtime'
printf '%s\n' "$unconstrained_boot" > "$history/packages/arch/reliefos-boot-current"
expect_history_failure 'boot package lacks a valid minimum runtime dependency'
printf '%s\n' "$wrong_arch_boot" > "$history/packages/arch/reliefos-boot-current"
expect_history_failure 'boot package architecture disagrees with its filename'
printf '%s\n' "$boot" > "$history/packages/arch/reliefos-boot-current"

# ReliefPackages is published alongside the other applications and must obey
# the same version, identity and runtime-dependency rules.
package=reliefos-packages
app_archive=$(<"$output/packages/arch/$package-current")
old_app=$package-5.3.4-1-x86_64.pkg.tar.zst
printf '%s\n' "$old_app" > "$history/packages/arch/$package-current"
expect_history_failure "$package package version is older"
printf '%s\n' "$app_archive" > "$history/packages/arch/$package-current"

mkdir "$fixture/changed-app" "$fixture/unconstrained-app"
docker run --rm --pull=never --read-only --network none --user "$(id -u):$(id -g)" \
    --mount "type=bind,src=$output/packages/arch/$app_archive,dst=/original,readonly" \
    --mount "type=bind,src=$fixture,dst=/fixture" "$image" bash -euc '
    bsdtar -xOf /original .PKGINFO > /fixture/changed-app/.PKGINFO
    printf "different package contents\n" > /fixture/changed-app/changed
    tar --zstd -cf /fixture/changed-app.pkg.tar.zst -C /fixture/changed-app .PKGINFO changed
    sed "/^depend = libreliefos/d" /fixture/changed-app/.PKGINFO > /fixture/unconstrained-app/.PKGINFO
    tar --zstd -cf /fixture/unconstrained-app.pkg.tar.zst -C /fixture/unconstrained-app .PKGINFO
'
cp -- "$fixture/changed-app.pkg.tar.zst" "$history/packages/arch/$app_archive"
expect_history_failure "$package package version has different contents"
cp -- "$fixture/unconstrained-app.pkg.tar.zst" "$history/packages/arch/$app_archive"
expect_history_failure "$package package lacks a valid minimum runtime dependency"
cp -- "$output/packages/arch/$app_archive" "$history/packages/arch/$app_archive"
printf 'testing RPR: kernel history retained, repeated and rejected conflicting or older releases\n'

if [[ ${2:-} == --with-rootfs ]]; then
    repository_url=${RPR_SERVER_URL:-$(<"$source_root/packages/arch/reliefos-keyring/production-url")}
    repository_url=${repository_url%/}
    ARCH_DESKTOP=icewm RPR_SNAPSHOT=$snapshot RPR_SERVER_URL=$repository_url \
        make -C "$source_root" O="$output" arch-rootfs
    archive=$output/arch-rootfs/reliefos-systemd-rootfs.tar.zst
    test -s "$archive"
    docker run --rm --pull=never --log-driver=none --read-only --network none \
        --cap-drop=ALL --security-opt=no-new-privileges \
        --mount "type=bind,src=$archive,dst=/rootfs.tar.zst,readonly" \
        "$image" tar --zstd -tf /rootfs.tar.zst > "$scratch/members"
    for member in ./bin ./etc/os-release ./etc/machine-id ./sbin \
        ./usr/bin/init ./usr/bin/dracut ./usr/bin/reliefos-mkinitramfs ./usr/bin/reliefos-mkbundle \
        ./usr/bin/reliefos-kernel-bundle ./usr/bin/reliefos-boot-preflight \
        ./usr/libexec/reliefos/kernel-bundle ./usr/libexec/reliefos/pacman-keyring \
        ./usr/lib/reliefos/kernel/current-release \
        ./usr/lib/dracut/dracut-functions.sh \
        ./usr/lib/systemd/systemd ./usr/lib/systemd/system/reliefos-boot-confirm.service \
        ./usr/lib/systemd/system/reliefos-pacman-init.service \
        ./usr/share/libalpm/hooks/reliefos-keyring-update.hook \
        ./etc/systemd/system/multi-user.target.wants/reliefos-boot-confirm.service \
        ./etc/systemd/system/multi-user.target.wants/reliefos-pacman-init.service \
        ./etc/pacman.conf ./etc/pacman.d/reliefos-rpr.conf ./etc/pacman.d/ladybird.conf ./usr/bin/reliefos-update \
        ./usr/share/pacman/keyrings/ladybird.gpg ./usr/share/pacman/keyrings/ladybird-trusted \
        ./usr/share/pacman/keyrings/ladybird-revoked \
        ./etc/systemd/system/multi-user.target.wants/systemd-networkd.service \
        ./etc/systemd/system/sysinit.target.wants/systemd-resolved.service \
        ./etc/resolv.conf ./usr/lib/systemd/network/89-reliefos-wired.network \
        ./usr/lib/udev/hwdb.bin \
        ./usr/bin/Xorg ./usr/bin/ly-dm ./usr/bin/icewm-session ./usr/bin/st ./usr/bin/dex \
        ./usr/bin/calc ./usr/bin/fileman ./usr/bin/osver ./usr/bin/ladybird ./opt/ladybird/bin/ladybird \
        ./usr/share/applications/org.ladybird.Ladybird.desktop ./etc/xdg/mimeapps.list \
        ./etc/reliefos/xdg/xfce4/helpers.rc ./usr/share/xfce4/helpers/org.ladybird.Ladybird.desktop \
        ./usr/libexec/reliefos/fileman-volume-helper \
        ./usr/share/polkit-1/actions/org.reliefos.fileman.policy \
        ./usr/share/applications/calc.desktop ./usr/share/applications/fileman.desktop \
        ./usr/share/applications/osver.desktop ./usr/share/reliefos/resources/logo.png \
        ./etc/systemd/system/graphical.target.wants/ly@tty1.service ./etc/systemd/system/default.target \
        ./usr/lib/systemd/system/ly@.service ./etc/pam.d/ly \
        ./usr/lib/systemd/system/ly@tty1.service.d/50-reliefos.conf \
        ./usr/lib/systemd/system/plymouth-quit.service.d/60-reliefos-desktop.conf \
        ./usr/lib/reliefos/desktop-session ./usr/lib/reliefos/xorg-login-server ./usr/lib/reliefos/xorg-prepare \
        ./etc/reliefos/desktop-session ./etc/reliefos/ly/config.ini \
        ./usr/share/reliefos/xsessions/reliefos.desktop \
        ./usr/etc/icewm ./etc/icewm/startup \
        ./usr/lib/locale/locale-archive ./etc/locale.conf \
        ./var/lib/systemd/catalog/database ./var/lib/pacman/local/; do
        grep -Fxq "$member" "$scratch/members"
    done
    if grep -Eq '^\./(usr/bin/xdm$|etc/pam\.d/xdm$|etc/(reliefos|X11)/xdm/|etc/systemd/system/(display-manager\.service$|[^/]+\.wants/xdm\.service$)|usr/lib/(reliefos/xdm-session$|systemd/system/xdm\.service($|\.d/))|var/lib/pacman/local/xorg-xdm-)' \
        "$scratch/members"; then
        printf 'rootfs includes an unexpected XDM login path\n' >&2
        exit 1
    fi
    docker run --rm -i --pull=never --log-driver=none --read-only --network none \
        --cap-drop=ALL --security-opt=no-new-privileges \
        --tmpfs /tmp:rw,nosuid,nodev,mode=1777 \
        --mount "type=bind,src=$archive,dst=/rootfs.tar.zst,readonly" \
        "$image" bash -s -- "$repository_url" <<'DEFAULTS'
set -euo pipefail
repository_url=$1
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
tar --zstd -xf /rootfs.tar.zst -C "$work" \
    ./etc/resolv.conf ./etc/pacman.conf ./etc/pacman.d/reliefos-rpr.conf \
    ./usr/libexec/reliefos/rpr-keyring ./usr/share/reliefos/rpr-production-url \
    ./usr/share/pacman/keyrings/reliefos-production.gpg \
    ./usr/share/pacman/keyrings/ladybird.gpg ./usr/share/pacman/keyrings/ladybird-trusted \
    ./etc/pacman.d/ladybird.conf ./etc/xdg/mimeapps.list \
    ./etc/reliefos/xdg/xfce4/helpers.rc ./usr/share/xfce4/helpers/org.ladybird.Ladybird.desktop \
    ./etc/pacman.d/mirrorlist ./usr/share/reliefos/pacman/mirrorlist \
    ./etc/systemd/system/multi-user.target.wants/reliefos-pacman-init.service \
    ./etc/systemd/system/multi-user.target.wants/systemd-networkd.service \
    ./etc/systemd/system/sysinit.target.wants/systemd-resolved.service \
    ./etc/systemd/system/graphical.target.wants/ly@tty1.service ./etc/systemd/system/default.target \
    ./etc/reliefos/desktop-session ./etc/locale.conf \
    ./usr/etc/icewm ./etc/icewm/startup ./etc/icewm/theme ./usr/share/icewm/themes/light/default.theme \
    ./usr/lib/systemd/network/89-reliefos-wired.network
[[ $(readlink -- "$work/etc/resolv.conf") == ../run/systemd/resolve/stub-resolv.conf ]]
[[ $(readlink -- "$work/etc/systemd/system/multi-user.target.wants/reliefos-pacman-init.service") == /usr/lib/systemd/system/reliefos-pacman-init.service ]]
grep -Fxq '[rpr]' "$work/etc/pacman.d/reliefos-rpr.conf"
grep -Fxq 'SigLevel = Required TrustedOnly' "$work/etc/pacman.d/reliefos-rpr.conf"
grep -Fxq "Server = $repository_url" "$work/etc/pacman.d/reliefos-rpr.conf"
expected_keyring=reliefos
if [[ $repository_url == "$(<"$work/usr/share/reliefos/rpr-production-url")" ]]; then
    expected_keyring=reliefos-production
fi
[[ $(sh "$work/usr/libexec/reliefos/rpr-keyring" "$work") == "$expected_keyring" ]]
test -s "$work/usr/share/pacman/keyrings/reliefos-production.gpg"
test -s "$work/usr/share/pacman/keyrings/ladybird.gpg"
grep -Fxq '550627EF1D1AC4D98BE05171A91E4BECC1DB2672:4:' "$work/usr/share/pacman/keyrings/ladybird-trusted"
grep -Fxq 'Include = /etc/pacman.d/ladybird.conf' "$work/etc/pacman.conf"
grep -Fxq '[ladybird]' "$work/etc/pacman.d/ladybird.conf"
grep -Fxq 'SigLevel = Required TrustedOnly' "$work/etc/pacman.d/ladybird.conf"
grep -Fxq 'Server = https://pacman.ladybird.org/$arch' "$work/etc/pacman.d/ladybird.conf"
for type in text/html application/xhtml+xml x-scheme-handler/http x-scheme-handler/https; do
    grep -Fxq "$type=org.ladybird.Ladybird.desktop;" "$work/etc/xdg/mimeapps.list"
done
grep -Fxq 'WebBrowser=org.ladybird.Ladybird' "$work/etc/reliefos/xdg/xfce4/helpers.rc"
grep -Fxq 'X-XFCE-Binaries=ladybird;' "$work/usr/share/xfce4/helpers/org.ladybird.Ladybird.desktop"
cmp -- "$work/etc/pacman.d/mirrorlist" "$work/usr/share/reliefos/pacman/mirrorlist"
grep -Fxq 'ParallelDownloads = 10' "$work/etc/pacman.conf"
grep -Fxq 'Color' "$work/etc/pacman.conf"
grep -Fxq 'ILoveCandy' "$work/etc/pacman.conf"
! grep -Eq '^[[:space:]]*DisableSandbox(Filesystem|Syscalls)?[[:space:]]*$' "$work/etc/pacman.conf"
grep -Fxq 'DownloadUser = alpm' "$work/etc/pacman.conf"
awk '/^Include = \/etc\/pacman.d\/reliefos-rpr.conf$/ { included = 1 } /^\[core\]$/ { core = included; exit } END { if (!core) exit 1 }' "$work/etc/pacman.conf"
for entry in multi-user.target.wants/systemd-networkd.service sysinit.target.wants/systemd-resolved.service; do
    target=$(readlink -- "$work/etc/systemd/system/$entry")
    [[ $target == /usr/lib/systemd/system/${entry##*/} ]]
done
for setting in '[Match]' 'Kind=!*' 'Type=ether' '[Network]' 'DHCP=yes' 'IPv6AcceptRA=yes'; do
    grep -Fxq "$setting" "$work/usr/lib/systemd/network/89-reliefos-wired.network"
done
printf 'rootfs network defaults: official units enabled and resolver stub selected\n'
[[ $(readlink -- "$work/etc/systemd/system/graphical.target.wants/ly@tty1.service") == /usr/lib/systemd/system/ly@.service ]]
[[ $(readlink -- "$work/etc/systemd/system/default.target") == /usr/lib/systemd/system/graphical.target ]]
[[ $(<"$work/etc/reliefos/desktop-session") == icewm ]]
[[ $(readlink -- "$work/usr/etc/icewm") == /etc/icewm ]]
[[ $(stat -c %a -- "$work/etc/icewm/startup") == 755 ]]
grep -Fxq 'Theme="light/default.theme"' "$work/etc/icewm/theme"
grep -Fxq LANG=en_US.UTF-8 "$work/etc/locale.conf"
printf 'rootfs desktop defaults: Ly, IceWM and en_US.UTF-8 selected\n'
DEFAULTS
    grep -Eq '^\./var/lib/pacman/local/dracut-[^/]+/desc$' "$scratch/members"
    grep -Eq '^\./var/lib/pacman/local/reliefos-boot-[^/]+/desc$' "$scratch/members"
    releases=("$output"/arch-kernel/stage/usr/lib/modules/*)
    [[ ${#releases[@]} == 1 && -d ${releases[0]} ]]
    release=${releases[0]##*/}
    update_entry=${current_kernel[1]%-x86_64.pkg.tar.zst}
    for member in "./usr/lib/modules/$release/rntImage" "./usr/lib/modules/$release/module.abi" \
        "./var/lib/pacman/local/$new_name-1-1/desc" "./var/lib/pacman/local/$update_entry/desc"; do
        grep -Fxq "$member" "$scratch/members" || {
            printf 'rootfs archive is missing %s\n' "$member" >&2
            exit 1
        }
    done
    for artifact in rntImage module.abi; do
        docker run --rm --pull=never --log-driver=none --read-only --network none \
            --cap-drop=ALL --security-opt=no-new-privileges \
            --mount "type=bind,src=$archive,dst=/rootfs.tar.zst,readonly" \
            "$image" tar --zstd -xOf /rootfs.tar.zst "./usr/lib/modules/$release/$artifact" > "$scratch/$artifact"
        cmp -- "${releases[0]}/$artifact" "$scratch/$artifact"
    done
    if grep -Eq '^\./((dev|proc|run|sys)/.+|etc/pacman\.d/gnupg(/|$)|var/lib/(dbus/machine-id|pacman/sync|reliefos/pacman-keyring\.ready)(/|$)|var/cache/pacman/pkg/.+)' "$scratch/members"; then
        printf 'rootfs archive contains temporary mounts, bootstrap state or cached packages\n' >&2
        exit 1
    fi
    RPR_SNAPSHOT=$snapshot RPR_SERVER_URL=$repository_url \
        make -C "$source_root" O="$output" arch-installer
    test -s "$output/images/reliefos-installer.iso"
    installer_archive=$output/arch-rootfs/reliefos-systemd-rootfs-installer.tar.zst
    docker run --rm --pull=never --log-driver=none --read-only --network none \
        --cap-drop=ALL --security-opt=no-new-privileges \
        --mount "type=bind,src=$installer_archive,dst=/rootfs.tar.zst,readonly" \
        "$image" tar --zstd -tf /rootfs.tar.zst > "$scratch/installer-members"
    if grep -Eq '^\./usr/bin/(ly-dm|xdm)$' "$scratch/installer-members"; then
        printf 'live installer unexpectedly includes a display manager\n' >&2
        exit 1
    fi
    for member in ./usr/bin/fileman ./usr/libexec/reliefos/fileman-volume-helper \
        ./usr/bin/ladybird ./opt/ladybird/bin/ladybird ./usr/bin/dbus-run-session \
        ./usr/share/applications/fileman.desktop ./usr/share/applications/org.ladybird.Ladybird.desktop \
        ./usr/share/mime/mime.cache; do
        grep -Fxq "$member" "$scratch/installer-members" || {
            printf 'installer runtime is missing %s\n' "$member" >&2
            exit 1
        }
    done
    docker run --rm --pull=never --log-driver=none --read-only --network none \
        --cap-drop=ALL --security-opt=no-new-privileges \
        --mount "type=bind,src=$installer_archive,dst=/rootfs.tar.zst,readonly" \
        "$image" tar --zstd -xOf /rootfs.tar.zst ./install/packages/packages.lst > "$scratch/installer-packages"
    awk '$2 ~ /^ly-[0-9].*\.pkg\.tar\./ { ly = 1 }
         $2 ~ /^xorg-xdm-[0-9]/ { xdm = 1 }
         END { exit !ly || xdm }' "$scratch/installer-packages" || {
        printf 'offline desktop requires Ly and must exclude XDM\n' >&2
        exit 1
    }
    xj380layer_archive=$(<"$output/packages/arch/reliefos-xj380layer-current")
    awk -v package="$xj380layer_archive" '$2 == package { found = 1 } END { exit !found }' \
        "$scratch/installer-packages" || { printf 'installer media is missing XJ380Layer\n' >&2; exit 1; }
    awk '$2 ~ /^ladybird-[0-9].*\.pkg\.tar\./ { found = 1 } END { exit !found }' \
        "$scratch/installer-packages" || { printf 'installer media is missing Ladybird\n' >&2; exit 1; }
    for member in ./install/packages/ladybird.db ./install/packages/ladybird.sig; do
        docker run --rm --pull=never --log-driver=none --read-only --network none \
            --cap-drop=ALL --security-opt=no-new-privileges \
            --mount "type=bind,src=$installer_archive,dst=/rootfs.tar.zst,readonly" \
            "$image" tar --zstd -xOf /rootfs.tar.zst "$member" > "$scratch/${member##*/}"
        test -s "$scratch/${member##*/}"
    done
fi
