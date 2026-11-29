#!/bin/bash
# Exercise the packaged hook with pacman in a disposable root.
set -euo pipefail
export LC_ALL=C

package=$(realpath -e -- "$1")
work=$(mktemp -d "${TMPDIR:-/tmp}/reliefos-boot-hook.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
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
    mkdir -p "$work/$name-$version"
    cat > "$work/$name-$version/.PKGINFO" <<PKG
pkgname = $name
pkgbase = $name
pkgver = $version-1
arch = x86_64
size = 0
PKG
    tar --owner=0 --group=0 --numeric-owner -czf "$work/$name-$version.pkg.tar.gz" \
        -C "$work/$name-$version" .PKGINFO
}
for version in 1 2 3 4 5 6; do make_package reliefos-kernel "$version"; done
make_package unrelated 1

# A newly installed hook must be considered when its package and the kernel
# enter the same transaction. The real updater cannot run in this minimal root.
"${install_package[@]}" -U "$package" "$work/reliefos-kernel-1.pkg.tar.gz" > "$work/initial.log" 2>&1
grep -Fq 'Preparing the ReliefOS kernel boot update' "$work/initial.log"
grep -q '^error:' "$work/initial.log"

cat > "$root/usr/bin/reliefos-boot-update" <<'SCRIPT'
#!/usr/bin/bash
printf '%s %s\n' "$1" "$2" >> /hook.calls
[[ ! -e /hook-fail ]]
SCRIPT
chmod 755 "$root/usr/bin/reliefos-boot-update"
"${pacman[@]}" --nodeps --noscriptlet -R reliefos-kernel
"${install_package[@]}" -U "$work/reliefos-kernel-2.pkg.tar.gz"
[[ $(cat "$root/hook.calls") == '/ /boot' ]]
"${install_package[@]}" -U "$work/unrelated-1.pkg.tar.gz"
[[ $(wc -l < "$root/hook.calls") == 1 ]]
"${install_package[@]}" -U "$work/reliefos-kernel-3.pkg.tar.gz"
[[ $(wc -l < "$root/hook.calls") == 2 ]]

touch "$root/hook-fail"
"${install_package[@]}" -U "$work/reliefos-kernel-4.pkg.tar.gz" > "$work/failure.log" 2>&1
[[ $(wc -l < "$root/hook.calls") == 3 ]]
grep -q '^error:' "$work/failure.log"
[[ $("${pacman[@]}" -Q reliefos-kernel) == 'reliefos-kernel 4-1' ]]
rm "$root/hook-fail"

ln -s /dev/null "$work/hooks/90-reliefos-boot-update.hook"
"${install_package[@]}" --hookdir "$work/hooks" -U "$work/reliefos-kernel-5.pkg.tar.gz"
[[ $(wc -l < "$root/hook.calls") == 3 ]]
"${install_package[@]}" -U "$work/reliefos-kernel-6.pkg.tar.gz"
[[ $(wc -l < "$root/hook.calls") == 4 ]]
printf 'reliefos-boot: pacman hook installation, upgrade, failure and masking verified\n'
