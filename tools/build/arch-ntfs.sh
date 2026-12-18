#!/bin/bash
# Prepare pinned SlateNTFS inputs and build the local FUSE package.
set -euo pipefail
operation=$1
source_root=$2
output=$3
profile=$4
jobs=$5
lock=$source_root/configs/application-sources.lock.json
cache=$output/downloads/application-sources
deps=$output/host/bin/reliefos-deps
patches=("$source_root"/patches/slate-ntfs/*.patch)
rust_inputs=$output/downloads/ntfs
manifest=$source_root/userland/fs/ntfs/core/Cargo.toml
builddir=$output/arch-package
export RELIEFOS_SOURCE_ROOT=$source_root RELIEFOS_PACKAGE_PROFILE=$profile
export RELIEFOS_NTFS_CARGO_HOME=$rust_inputs/cargo

fail() { printf 'reliefos-ntfs: %s\n' "$*" >&2; exit 1; }

sh "$source_root/tools/build/fetch.sh" --deps "$deps" --lock "$lock" --cache "$cache" --only slate-ntfs --verify-only
url=$("$deps" --lock "$lock" --id slate-ntfs --print url)
digest=$("$deps" --lock "$lock" --id slate-ntfs --print sha256)
directory=$("$deps" --lock "$lock" --id slate-ntfs --print directory)
patch_hash=$(cat "${patches[@]}" | sha256sum)
vendor_hash=$(cat "$manifest" "${manifest%/*}/Cargo.lock" | sha256sum)
export RELIEFOS_SLATE_NTFS_DIR=$builddir/inputs/slate-ntfs-$digest-${patch_hash%% *}
export RELIEFOS_NTFS_VENDOR_DIR=$rust_inputs/vendor-${vendor_hash%% *}

pending=
trap 'if [[ -n $pending ]]; then rm -rf -- "$pending"; fi' EXIT
mkdir -p -- "$builddir/inputs" "$RELIEFOS_NTFS_CARGO_HOME"
if [[ ! -f $RELIEFOS_SLATE_NTFS_DIR/.prepared ]]; then
    pending=$(mktemp -d "$builddir/inputs/.slate-ntfs.XXXXXXXX")
    tar -xf "$cache/${url##*/}" --directory "$pending" --strip-components=1 \
        --no-same-owner --no-same-permissions "$directory/Cargo.toml" "$directory/LICENSE" \
        "$directory/src" "$directory/kernel"
    for patchfile in "${patches[@]}"; do
        patch --batch --forward --fuzz=0 -d "$pending" -p1 < "$patchfile"
    done
    touch "$pending/.prepared"
    mv -T -- "$pending" "$RELIEFOS_SLATE_NTFS_DIR"
    pending=
fi

export CARGO_HOME=$RELIEFOS_NTFS_CARGO_HOME
cargo_inputs=(--manifest-path "$manifest"
    --config "patch.crates-io.slate-ntfs-tools.path=\"$RELIEFOS_SLATE_NTFS_DIR/src/tools\"")
if [[ $operation == fetch && ! -f $RELIEFOS_NTFS_VENDOR_DIR/.prepared ]]; then
    pending=$(mktemp -d "$rust_inputs/.vendor.XXXXXXXX")
    cargo vendor --locked "${cargo_inputs[@]}" "$pending" >/dev/null
    touch "$pending/.prepared"
    mv -T -- "$pending" "$RELIEFOS_NTFS_VENDOR_DIR"
    pending=
fi

[[ -f $RELIEFOS_NTFS_VENDOR_DIR/.prepared ]] || fail 'missing locked Rust dependencies, run make fetch'
if [[ $operation == fetch || $operation == fetch-check ]]; then
    cargo metadata --format-version 1 --frozen "${cargo_inputs[@]}" \
        --config 'source.crates-io.replace-with="reliefos-ntfs-vendor"' \
        --config "source.reliefos-ntfs-vendor.directory=\"$RELIEFOS_NTFS_VENDOR_DIR\"" >/dev/null
    exit
fi
[[ $operation == build ]] || fail "unknown operation: $operation"

sequence=${RELIEFOS_KERNEL_PACKAGE_SEQUENCE:?missing package sequence}
[[ $sequence =~ ^[1-9][0-9]*$ ]] || fail 'invalid package sequence'
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$source_root" show -s --format=%ct HEAD)}
packages=$output/packages/arch
mkdir -p -- "$packages"
pending=$(mktemp -d "$packages/.reliefos-ntfs.XXXXXXXX")
makepkg --dir "$source_root/packages/arch/reliefos-ntfs" --nocolor --nosign --nodeps \
    BUILDDIR="$builddir" SRCDEST="$builddir" PKGDEST="$pending" MAKEFLAGS="-j$jobs"

version=$(sed -n 's/^release_version=//p' "$source_root/configs/build-version")
expected=$version-1.$sequence
name=reliefos-ntfs-$expected-x86_64.pkg.tar.zst
archive=$pending/$name
[[ -f $archive && $(pacman -Qp -- "$archive") == "reliefos-ntfs $expected" ]] || fail 'invalid package metadata'
target=$packages/$name
if [[ -e $target || -L $target ]]; then
    [[ -f $target && ! -L $target ]] && cmp -s -- "$archive" "$target" ||
        fail 'existing package with the same identity has different contents'
else
    mv -- "$archive" "$target"
fi
printf '%s\n' "$name" > "$pending/current"
mv -fT -- "$pending/current" "$packages/reliefos-ntfs-current"
printf 'reliefos-ntfs package: %s\n' "$target"
