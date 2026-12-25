#!/bin/bash
# The native contract runner invokes every suite through /bin/sh.
if [ -z "${BASH_VERSION:-}" ]; then
    exec bash "$0" "$@"
fi
# Bash invoked as sh enables POSIX mode, which rejects PKGBUILD function names.
set +o posix
set -euo pipefail
src=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
mkdir -p "$src/out/tmp"
work=$(mktemp -d "$src/out/tmp/reliefdriver-test.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT HUP INT TERM
"${HOSTCXX:-c++}" -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -fno-sanitize-recover=all -g \
    -I"$src/userland/apps/reliefdriver" "$src/tools/tests/reliefdriver_test.cpp" \
    "$src/userland/apps/reliefdriver/model.cpp" -o "$work/model"
"$work/model" "$work"
for language in zh_CN ja_JP; do
    msgfmt -c --check -o "$work/$language.mo" "$src/configs/nls/po/reliefdriver/$language.po"
done
python3 - "$src" "$work" <<'PY'
import ast
import gettext
from pathlib import Path
import re
import sys
root, work = map(Path, sys.argv[1:])
sources = list((root / 'userland/apps/reliefdriver').glob('*.cpp'))
sources += [root / 'configs/nls/messages/reliefdriver.c', root / 'userland/apps/fltk_support.h']
messages = set()
for path in sources:
    messages.update(ast.literal_eval('"' + text + '"') for text in re.findall(r'\bT\("((?:[^"\\]|\\.)*)"\)', path.read_text()))
for language in ('zh_CN', 'ja_JP'):
    with (work / (language + '.mo')).open('rb') as stream:
        catalog = gettext.GNUTranslations(stream)
    missing = sorted(text for text in messages if catalog.gettext(text) == text)
    assert not missing, (language, missing)
print('PASS ReliefDriver Chinese and Japanese message coverage')
PY
if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate "$src/userland/apps/reliefdriver/reliefdriver.desktop"
fi
# Exercise the real package function, including the graphical sudo askpass.
export RELIEFOS_SOURCE_ROOT=$src RELIEFOS_KERNEL_PACKAGE_SEQUENCE=1
BUILDDIR=$work/build
pkgdir=$work/package
mkdir -p "$BUILDDIR/kbuild/glibc/bin"
printf '#!/bin/sh\nexit 0\n' > "$BUILDDIR/kbuild/glibc/bin/reliefdriver"
# shellcheck disable=SC1091
source "$src/packages/arch/reliefos-apps/PKGBUILD"
# Consumed by the sourced package function.
# shellcheck disable=SC2034
pkgname=reliefos-reliefdriver
package_reliefos-reliefdriver
test -x "$pkgdir/usr/bin/reliefdriver"
test -x "$pkgdir/usr/libexec/reliefos/reliefdriver-askpass"
test -s "$pkgdir/usr/share/applications/reliefdriver.desktop"
for language in zh_CN ja_JP; do test -s "$pkgdir/usr/share/locale/$language/LC_MESSAGES/reliefdriver.mo"; done
for size in 16 32 48 64 128 256; do test -s "$pkgdir/usr/share/icons/hicolor/${size}x${size}/apps/reliefos-reliefdriver.png"; done
declare -a guest_packages=()
for profile in installer icewm xfce console; do
    reliefos_guest_packages "$profile"
    [[ " ${guest_packages[*]} " == *' rpr/reliefos-reliefdriver '* ]]
done
printf '%s\n' 'PASS ReliefDriver package, translations and default installation profiles'
