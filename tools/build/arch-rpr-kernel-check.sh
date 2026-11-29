#!/bin/bash
# Check the kernel packages with the same pacman implementation used by clients.
set -euo pipefail
export LC_ALL=C
payload=$1
update=$2
previous=$3
shift 3

fail() { printf 'arch-rpr-testing: %s\n' "$*" >&2; exit 1; }
for archive in "$@"; do
    name=${archive%-1-1-x86_64.pkg.tar.zst}
    [[ $(pacman -Qp -- "/rpr-work/site/$archive") == "$name 1-1" ]] ||
        fail "kernel archive metadata disagrees with its filename: $archive"
done

version=${update#reliefos-kernel-}
version=${version%-x86_64.pkg.tar.zst}
[[ $(pacman -Qp -- "/rpr-work/site/$update") == "reliefos-kernel $version" ]] ||
    fail 'kernel update metadata disagrees with its filename'
name=${payload%-1-1-x86_64.pkg.tar.zst}
metadata=$(bsdtar -xOf "/rpr-work/site/$update" .PKGINFO)
[[ $(grep '^depend = ' <<< "$metadata") == "depend = $name=1-1" ]] ||
    fail 'kernel update does not depend on the selected versioned kernel'

if [[ -n $previous ]]; then
    old=$(pacman -Qp -- "$previous")
    [[ $old == 'reliefos-kernel '* ]] || fail 'previous kernel update metadata is invalid'
    comparison=$(vercmp "$version" "${old#reliefos-kernel }")
    [[ $comparison != -1 ]] || fail 'kernel update version is older than the previous snapshot'
    if [[ $comparison == 0 ]]; then
        cmp -s -- "/rpr-work/site/$update" "$previous" ||
            fail 'kernel update version has different contents from the previous snapshot'
    fi
fi
