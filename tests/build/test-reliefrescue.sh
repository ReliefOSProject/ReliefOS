#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
if [ -z "${BASH_VERSION:-}" ]; then exec bash "$0" "$@"; fi
set +o posix
set -euo pipefail
src=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
mkdir -p "$src/out/tmp"
work=$(mktemp -d "$src/out/tmp/reliefrescue-test.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT HUP INT TERM
"${HOSTCXX:-c++}" -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -fno-sanitize-recover=all -g \
    -I"$src/userland/apps/reliefrescue" "$src/tools/tests/reliefrescue_test.cpp" \
    "$src/userland/apps/reliefrescue/model.cpp" $(pkg-config --cflags --libs json-c) -o "$work/model"
"$work/model"
for language in zh_CN ja_JP; do
    msgfmt -c --check -o "$work/$language.mo" "$src/configs/nls/po/reliefrescue/$language.po"
done
python3 - "$src" "$work" <<'PY'
import ast
import gettext
from pathlib import Path
import re
import sys
root, work = map(Path, sys.argv[1:])
sources = list((root / 'userland/apps/reliefrescue').glob('*.cpp'))
sources += list((root / 'userland/apps').glob('fltk_*.h'))
messages = {ast.literal_eval('"' + value + '"') for path in sources
            for value in re.findall(r'\b(?:T|N_)\("((?:[^"\\]|\\.)*)"\)', path.read_text())}
for language in ('zh_CN', 'ja_JP'):
    with (work / (language + '.mo')).open('rb') as stream:
        catalog = gettext.GNUTranslations(stream)
    missing = sorted(text for text in messages if catalog.gettext(text) == text)
    assert not missing, (language, missing)
print('PASS ReliefRescue Chinese and Japanese message coverage')
PY
export RELIEFOS_SOURCE_ROOT=$src RELIEFOS_KERNEL_PACKAGE_SEQUENCE=1
BUILDDIR=$work/build
pkgdir=$work/package
mkdir -p "$BUILDDIR/kbuild/glibc/bin"
printf '#!/bin/sh\nexit 0\n' > "$BUILDDIR/kbuild/glibc/bin/reliefrescue"
# shellcheck disable=SC1091
source "$src/packages/arch/reliefos-apps/PKGBUILD"
# shellcheck disable=SC2034
pkgname=reliefos-reliefrescue
package_reliefos-reliefrescue
test -x "$pkgdir/usr/bin/reliefrescue"
test -s "$pkgdir/usr/share/applications/reliefrescue.desktop"
test -s "$pkgdir/usr/share/polkit-1/actions/org.reliefos.rescue.policy"
cmp "$src/resources/licenses/fltk-tigervnc/LICENSE" \
    "$pkgdir/usr/share/licenses/$pkgname/TigerVNC-theme-LICENSE"
for language in zh_CN ja_JP; do test -s "$pkgdir/usr/share/locale/$language/LC_MESSAGES/reliefrescue.mo"; done
for size in 16 32 48 64 128 256; do test -s "$pkgdir/usr/share/icons/hicolor/${size}x${size}/apps/reliefos-reliefrescue.png"; done
for profile in installer icewm xfce console; do
    for layer in 0 1; do
        reliefos_guest_packages "$profile" "$layer"
        if [[ $profile == installer ]]; then
            [[ " ${guest_packages[*]} " == *' rpr/reliefos-reliefrescue '* ]]
        else
            [[ " ${guest_packages[*]} " != *' rpr/reliefos-reliefrescue '* ]]
        fi
    done
done
if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate "$src/userland/apps/reliefrescue/reliefrescue.desktop"
fi
printf '%s\n' 'PASS ReliefRescue package, policy, icons and installer-only profiles'
