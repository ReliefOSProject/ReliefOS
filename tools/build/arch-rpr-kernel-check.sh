#!/bin/bash
# Check the kernel packages with the same pacman implementation used by clients.
set -euo pipefail
export LC_ALL=C
payload=$1
update=$2
previous=$3
history=$4
rebuilt=$5
shift 5
site=$PWD

fail() { printf 'arch-rpr-testing: %s\n' "$*" >&2; exit 1; }

package_payload_digest() {
    # Keep package metadata and installed members. The build environment in
    # .BUILDINFO also changes the checksum index in .MTREE.
    zstd -dc -- "$1" | {
        # Drain padding after tar reaches the end marker so zstd can finish
        # and report any decompression errors through pipefail.
        tar --delete --anchored --blocking-factor=1 --file=- -- .BUILDINFO .MTREE &&
            cat >/dev/null
    } | sha256sum
}

if [[ -n $rebuilt ]]; then
    published_digest=$(package_payload_digest "$site/$payload") ||
        fail "cannot read previously published kernel package: $payload"
    rebuilt_digest=$(package_payload_digest "$rebuilt") ||
        fail "cannot read rebuilt kernel package: $payload"
    [[ $published_digest == "$rebuilt_digest" ]] ||
        fail "kernel package identity has different contents from the previous snapshot: $payload"
fi

for archive in "$@"; do
    name=${archive%-1-1-x86_64.pkg.tar.zst}
    [[ $(pacman -Qp -- "$site/$archive") == "$name 1-1" ]] ||
        fail "kernel archive metadata disagrees with its filename: $archive"
done

version=${update#reliefos-kernel-}
version=${version%-x86_64.pkg.tar.zst}
[[ $(pacman -Qp -- "$site/$update") == "reliefos-kernel $version" ]] ||
    fail 'kernel update metadata disagrees with its filename'
name=${payload%-1-1-x86_64.pkg.tar.zst}
metadata=$(bsdtar -xOf "$site/$update" .PKGINFO)
[[ $(grep '^depend = ' <<< "$metadata") == "depend = $name=1-1" ]] ||
    fail 'kernel update does not depend on the selected versioned kernel'

if [[ -n $previous ]]; then
    old=$(pacman -Qp -- "$previous")
    [[ $old == 'reliefos-kernel '* ]] || fail 'previous kernel update metadata is invalid'
    comparison=$(vercmp "$version" "${old#reliefos-kernel }")
    [[ $comparison != -1 ]] || fail 'kernel update version is older than the previous snapshot'
    if [[ $comparison == 0 ]]; then
        cmp -s -- "$site/$update" "$previous" ||
            fail 'kernel update version has different contents from the previous snapshot'
    fi
fi

# Current payload plus one distinct fallback. History is signed by the host
# and ordered by publication, not lexicographic hashes or semantic releases.
declare -A available=()
for archive in "$@"; do available[$archive]=1; done
[[ ${available[$payload]+yes} ]] || fail 'current update has no matching kernel payload'
fallback=
if [[ -n $previous ]]; then
    metadata=$(bsdtar -xOf "$previous" .PKGINFO)
    dependency=$(sed -n 's/^depend = \(reliefos-kernel-.*\)=1-1$/\1/p' <<< "$metadata")
    prior=$dependency-1-1-x86_64.pkg.tar.zst
    [[ -n $dependency && ${available[$prior]+yes} ]] || fail 'previous update has no matching kernel payload'
    if [[ $prior != "$payload" ]]; then fallback=$prior; fi
fi
if [[ -n $history ]]; then
    mapfile -t ordered < "$history"
    (( ${#ordered[@]} >= 1 && ${#ordered[@]} <= 2 )) || fail 'invalid kernel history length'
    [[ ${ordered[0]} == "$prior" ]] || fail 'kernel history disagrees with previous update'
    declare -A seen=()
    for archive in "${ordered[@]}"; do
        [[ $archive =~ ^reliefos-kernel-[a-z0-9._+-]+-[0-9a-f]{64}-1-1-x86_64\.pkg\.tar\.zst$ ]] ||
            fail 'invalid kernel history member'
        [[ ${available[$archive]+yes} && ! ${seen[$archive]+yes} ]] || fail 'invalid kernel history member'
        seen[$archive]=1
        if [[ -z $fallback && $archive != "$payload" ]]; then fallback=$archive; fi
    done
elif [[ -z $fallback ]]; then
    # Migration from unbounded snapshots: use the most recent package build
    # time only when no publication-order record exists yet.
    latest=-1
    for archive in "$@"; do
        [[ $archive != "$payload" ]] || continue
        metadata=$(bsdtar -xOf "$site/$archive" .PKGINFO)
        date=$(sed -n 's/^builddate = //p' <<< "$metadata")
        date=${date:-0}
        [[ $date =~ ^[0-9]{1,12}$ ]] || fail 'invalid historical kernel build time'
        if (( 10#$date > latest )); then latest=$((10#$date)); fallback=$archive; fi
    done
fi
printf '%s\n' "$payload" > "$site/kernel-history"
if [[ -n $fallback ]]; then printf '%s\n' "$fallback" >> "$site/kernel-history"; fi
for archive in "$@"; do
    if [[ $archive != "$payload" && $archive != "$fallback" ]]; then
        rm -f -- "$site/$archive" "$site/$archive.sig"
    fi
done
