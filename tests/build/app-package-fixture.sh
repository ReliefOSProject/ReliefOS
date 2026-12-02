#!/bin/bash
# Exercise the actual split-package functions with disposable build products.
set -euo pipefail

root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd -P)
app=${1:?missing application}
case $app in reliefcapture|reliefdiagram|reliefplayer) ;; *) exit 2 ;; esac
tmp_root=${TMPDIR:-$root/out/tmp}
mkdir -p "$tmp_root"
work=$(mktemp -d "$tmp_root/$app-package.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM

export RELIEFOS_SOURCE_ROOT=$root RELIEFOS_KERNEL_PACKAGE_SEQUENCE=1
BUILDDIR=$work/build
pkgdir=$work/package
mkdir -p "$BUILDDIR/kbuild/glibc/bin" "$pkgdir"
printf '#!/bin/sh\nexit 0\n' > "$BUILDDIR/kbuild/glibc/bin/$app"

# The package function populates exactly one package root, as makepkg does.
source "$root/packages/arch/reliefos-apps/PKGBUILD"
pkgname=reliefos-$app
"package_$pkgname"

test -x "$pkgdir/usr/bin/$app"
test -f "$pkgdir/usr/share/applications/$app.desktop"
test -f "$pkgdir/usr/lib/reliefos/apps/$app/$app.bmp"
for size in 16 32 48 64 128 256; do
    test -f "$pkgdir/usr/share/icons/hicolor/${size}x${size}/apps/reliefos-$app.png"
done
for locale in zh_CN ja_JP; do
    test -s "$pkgdir/usr/share/locale/$locale/LC_MESSAGES/$app.mo"
done
test -f "$pkgdir/usr/share/licenses/$pkgname/LICENSE"
test -f "$pkgdir/usr/share/licenses/$pkgname/NOTICE"

case $app in
    reliefdiagram)
        test -f "$pkgdir/usr/share/mime/packages/reliefdiagram.xml"
        [[ " ${depends[*]} " == *' shared-mime-info '* ]]
        ;;
    reliefplayer)
        test -f "$pkgdir/usr/share/licenses/$pkgname/minimp3-NOTICE"
        [[ " ${depends[*]} " == *' ffmpeg '* ]]
        ;;
esac
printf '%s split-package files and dependencies are present\n' "$pkgname"
