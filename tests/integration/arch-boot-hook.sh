#!/bin/bash
# Exercise the packaged hook with pacman in a disposable root.
set -euo pipefail
export LC_ALL=C

package=$(realpath -e -- "$1")
work=$(mktemp -d "${TMPDIR:-/tmp}/reliefos-boot-hook.XXXXXXXX")
cleanup() {
    local result=$?
    if (( result != 0 )); then
        for log in "$work"/*.log; do
            [[ -f $log ]] || continue
            printf 'reliefos-boot-hook failure log %s\n' "${log##*/}" >&2
            cat -- "$log" >&2
        done
    fi
    rm -rf -- "$work"
}
trap cleanup EXIT
root=$work/root
mkdir -p "$root/usr/bin" "$root/usr/lib" "$root/var/lib/pacman" "$work/cache" "$work/hooks"
install -m755 /usr/bin/bash "$root/usr/bin/bash"
for library in /usr/lib/libreadline.so.8 /usr/lib/libncursesw.so.6 \
    /usr/lib/libc.so.6 /usr/lib/ld-linux-x86-64.so.2; do
    install -m755 "$(realpath -e -- "$library")" "$root$library"
done
ln -s usr/lib "$root/lib64"
cat > "$work/pacman.conf" <<'CONF'
[options]
Architecture = x86_64
SigLevel = Never
CONF
pacman=(pacman --config "$work/pacman.conf" --root "$root" --dbpath "$root/var/lib/pacman"
    --cachedir "$work/cache" --logfile "$work/pacman.log" --noconfirm)
install_package=("${pacman[@]}" --nodeps --nodeps --noscriptlet)

make_package() {
    local name=$1 version=$2
    local -a entries=(.PKGINFO)
    mkdir -p "$work/$name-$version"
    cat > "$work/$name-$version/.PKGINFO" <<PKG
pkgname = $name
pkgbase = $name
pkgver = $version-1
arch = x86_64
size = 0
PKG
    if [[ $name == reliefos-kernel ]]; then
        mkdir -p "$work/$name-$version/usr/lib/reliefos/kernel"
        printf 'test-release-%s\n' "$version" > "$work/$name-$version/usr/lib/reliefos/kernel/current-release"
        entries+=(usr)
    fi
    tar --owner=0 --group=0 --numeric-owner -czf "$work/$name-$version.pkg.tar.gz" \
        -C "$work/$name-$version" "${entries[@]}"
}
for version in 1 2 3 4 5 6 7 8; do make_package reliefos-kernel "$version"; done
make_package unrelated 1

# Fresh-root assembly masks the post hook while installing both packages.
ln -s /dev/null "$work/hooks/90-reliefos-boot-update.hook"
"${install_package[@]}" --hookdir "$work/hooks" -U "$package" "$work/reliefos-kernel-1.pkg.tar.gz" \
    > "$work/initial-masked.log" 2>&1
cat "$work/initial-masked.log"
if grep -Eq 'Checking the ReliefOS boot filesystem|Preparing the ReliefOS kernel boot update|^error:' \
    "$work/initial-masked.log"; then
    echo 'unexpected hook execution during masked fresh-root installation' >&2
    exit 1
fi
[[ -s $root/usr/share/libalpm/hooks/60-reliefos-boot-preflight.hook ]]
[[ $("${pacman[@]}" -Q reliefos-kernel) == 'reliefos-kernel 1-1' ]]
[[ $(cat "$root/usr/lib/reliefos/kernel/current-release") == test-release-1 ]]
"${pacman[@]}" --nodeps --noscriptlet -R reliefos-boot reliefos-kernel
rm "$work/hooks/90-reliefos-boot-update.hook"
[[ ! -e $root/usr/share/libalpm/hooks/60-reliefos-boot-preflight.hook ]]
[[ ! -e $root/usr/share/libalpm/hooks/90-reliefos-boot-update.hook ]]

# The first transaction installs the hooks before its PostTransaction phase.
# The real updater cannot run in this minimal root.
"${install_package[@]}" -U "$package" "$work/reliefos-kernel-1.pkg.tar.gz" > "$work/initial.log" 2>&1
grep -Fq 'Preparing the ReliefOS kernel boot update' "$work/initial.log"
grep -q '^error:' "$work/initial.log"
cat "$work/initial.log"
[[ -s $root/usr/share/libalpm/hooks/60-reliefos-boot-preflight.hook ]]
if grep -Fq 'Checking the ReliefOS boot filesystem' "$work/initial.log"; then
    echo 'unexpected PreTransaction execution before hook installation' >&2
    exit 1
fi

cat > "$root/usr/bin/reliefos-boot-preflight" <<'SCRIPT'
#!/usr/bin/bash
printf '%s %s\n' "$1" "$2" >> /preflight.calls
printf 'pre\n' >> /hook.order
[[ ! -e /preflight-fail ]]
SCRIPT
cat > "$root/usr/bin/reliefos-boot-update" <<'SCRIPT'
#!/usr/bin/bash
printf '%s %s\n' "$1" "$2" >> /hook.calls
printf 'post\n' >> /hook.order
[[ ! -e /hook-fail ]]
SCRIPT
chmod 755 "$root/usr/bin/reliefos-boot-preflight" "$root/usr/bin/reliefos-boot-update"
"${pacman[@]}" --nodeps --noscriptlet -R reliefos-kernel

touch "$root/preflight-fail"
if "${install_package[@]}" -U "$work/reliefos-kernel-2.pkg.tar.gz" > "$work/pre-install-failure.log" 2>&1; then
    echo 'failed PreTransaction check did not abort kernel installation' >&2
    exit 1
fi
grep -q '^error:' "$work/pre-install-failure.log"
cat "$work/pre-install-failure.log"
if "${pacman[@]}" -Q reliefos-kernel > /dev/null 2>&1; then
    echo 'aborted kernel installation changed the package database' >&2
    exit 1
fi
[[ $(cat "$root/preflight.calls") == '/boot 134217728' && ! -e $root/hook.calls ]]
[[ ! -e $root/usr/lib/reliefos/kernel/current-release ]]
rm "$root/preflight-fail"

"${install_package[@]}" -U "$work/reliefos-kernel-2.pkg.tar.gz"
[[ $(cat "$root/hook.calls") == '/ /boot' ]]
"${install_package[@]}" -U "$work/unrelated-1.pkg.tar.gz"
[[ $(wc -l < "$root/hook.calls") == 1 && $(wc -l < "$root/preflight.calls") == 2 ]]

touch "$root/preflight-fail"
if "${install_package[@]}" -U "$work/reliefos-kernel-3.pkg.tar.gz" > "$work/pre-upgrade-failure.log" 2>&1; then
    echo 'failed PreTransaction check did not abort kernel upgrade' >&2
    exit 1
fi
grep -q '^error:' "$work/pre-upgrade-failure.log"
cat "$work/pre-upgrade-failure.log"
[[ $("${pacman[@]}" -Q reliefos-kernel) == 'reliefos-kernel 2-1' ]]
[[ $(cat "$root/usr/lib/reliefos/kernel/current-release") == test-release-2 ]]
[[ $(wc -l < "$root/hook.calls") == 1 && $(wc -l < "$root/preflight.calls") == 3 ]]
rm "$root/preflight-fail"

"${install_package[@]}" -U "$work/reliefos-kernel-3.pkg.tar.gz"
[[ $(wc -l < "$root/hook.calls") == 2 ]]

touch "$root/hook-fail"
"${install_package[@]}" -U "$work/reliefos-kernel-4.pkg.tar.gz" > "$work/failure.log" 2>&1
[[ $(wc -l < "$root/hook.calls") == 3 ]]
grep -q '^error:' "$work/failure.log"
cat "$work/failure.log"
[[ $("${pacman[@]}" -Q reliefos-kernel) == 'reliefos-kernel 4-1' ]]
[[ $(cat "$root/usr/lib/reliefos/kernel/current-release") == test-release-4 ]]
rm "$root/hook-fail"

ln -s /dev/null "$work/hooks/90-reliefos-boot-update.hook"
"${install_package[@]}" --hookdir "$work/hooks" -U "$work/reliefos-kernel-5.pkg.tar.gz"
[[ $(wc -l < "$root/hook.calls") == 3 && $(wc -l < "$root/preflight.calls") == 6 ]]
ln -s /dev/null "$work/hooks/60-reliefos-boot-preflight.hook"
touch "$root/preflight-fail"
"${install_package[@]}" --hookdir "$work/hooks" -U "$work/reliefos-kernel-6.pkg.tar.gz"
[[ $("${pacman[@]}" -Q reliefos-kernel) == 'reliefos-kernel 6-1' ]]
[[ $(wc -l < "$root/hook.calls") == 3 && $(wc -l < "$root/preflight.calls") == 6 ]]
rm "$root/preflight-fail"
"${install_package[@]}" -U "$work/reliefos-kernel-7.pkg.tar.gz"
[[ $(wc -l < "$root/hook.calls") == 4 && $(wc -l < "$root/preflight.calls") == 7 ]]
[[ $(cat "$root/hook.order") == $'pre\npre\npost\npre\npre\npost\npre\npost\npre\npre\npost' ]]

# A simultaneous boot-package reinstall still uses the installed preflight.
touch "$root/preflight-fail"
if "${install_package[@]}" -U "$package" "$work/reliefos-kernel-8.pkg.tar.gz" > "$work/pre-reinstall-failure.log" 2>&1; then
    echo 'boot package reinstall bypassed the installed PreTransaction check' >&2
    exit 1
fi
cat "$work/pre-reinstall-failure.log"
[[ $("${pacman[@]}" -Q reliefos-kernel) == 'reliefos-kernel 7-1' ]]
[[ $(cat "$root/usr/lib/reliefos/kernel/current-release") == test-release-7 ]]
[[ $(wc -l < "$root/hook.calls") == 4 && $(wc -l < "$root/preflight.calls") == 8 ]]
printf 'reliefos-boot: pacman pre/post hooks, AbortOnFail, retries and masking verified\n'
