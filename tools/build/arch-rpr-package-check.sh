#!/bin/bash
# Check package metadata and comparisons in the isolated Arch userspace.
set -euo pipefail
export LC_ALL=C
runtime=$1
runtime_version=$2
previous_runtime_version=$3
boot=$4
boot_version=$5
boot_arch=$6
previous_boot_version=$7
shift 7

fail() { printf 'arch-rpr-testing: %s\n' "$*" >&2; exit 1; }

[[ $(pacman -Qp -- "$runtime") == "libreliefos $runtime_version" ]] ||
    fail 'runtime package metadata disagrees with its filename'
if [[ -n $previous_runtime_version ]]; then
    previous_runtime=../previous-runtime.pkg.tar.zst
    [[ $(pacman -Qp -- "$previous_runtime") == "libreliefos $previous_runtime_version" ]] ||
        fail 'previous runtime package metadata disagrees with its filename'
    comparison=$(vercmp "$runtime_version" "$previous_runtime_version")
    [[ $comparison != -1 ]] || fail 'runtime package version is older than the previous snapshot'
    if [[ $comparison == 0 ]]; then
        cmp -s -- "$previous_runtime" "$runtime" ||
            fail 'runtime package version has different contents from the previous snapshot'
    fi
fi

for contract in "$@"; do
    IFS='|' read -r name archive version glibc_only previous_version <<< "$contract"
    [[ $(pacman -Qp -- "$archive") == "$name $version" ]] ||
        fail "$name package metadata disagrees with its filename"
    app_metadata=$(bsdtar -xOf "$archive" .PKGINFO) || fail "cannot read $name package metadata"
    mapfile -t app_runtime_dependencies < <(printf '%s\n' "$app_metadata" |
        awk '/^depend = libreliefos([<>=]|$)/ {sub(/^depend = /, ""); print}')
    if [[ $glibc_only == 1 ]]; then
        if [[ ${#app_runtime_dependencies[@]} != 0 ]] || ! grep -Fxq 'depend = glibc' <<< "$app_metadata"; then
            fail "$name package must depend on glibc directly"
        fi
    else
        app_dependency_pattern='^libreliefos>=([0-9][A-Za-z0-9._+]*)-([0-9]+(\.[0-9]+)?)$'
        [[ ${#app_runtime_dependencies[@]} == 1 && ${app_runtime_dependencies[0]} =~ $app_dependency_pattern ]] ||
            fail "$name package lacks a valid minimum runtime dependency"
        app_runtime_version=${BASH_REMATCH[1]}-${BASH_REMATCH[2]}
        comparison=$(vercmp "$runtime_version" "$app_runtime_version")
        [[ $comparison != -1 ]] || fail "$name package requires a newer runtime"
    fi
    if [[ -n $previous_version ]]; then
        previous_archive=../previous-$name.pkg.tar.zst
        [[ $(pacman -Qp -- "$previous_archive") == "$name $previous_version" ]] ||
            fail "previous $name package metadata disagrees with its filename"
        comparison=$(vercmp "$version" "$previous_version")
        [[ $comparison != -1 ]] || fail "$name package version is older than the previous snapshot"
        if [[ $comparison == 0 ]]; then
            cmp -s -- "$previous_archive" "$archive" ||
                fail "$name package version has different contents from the previous snapshot"
        fi
    fi
done

if [[ -n $previous_boot_version ]]; then
    previous_boot=../previous-boot.pkg.tar.zst
    [[ $(pacman -Qp -- "$previous_boot") == "reliefos-boot $previous_boot_version" ]] ||
        fail 'previous boot package metadata disagrees with its filename'
    comparison=$(vercmp "$boot_version" "$previous_boot_version")
    [[ $comparison != -1 ]] || fail 'boot package version is older than the previous snapshot'
    if [[ $comparison == 0 ]]; then
        cmp -s -- "$previous_boot" "$boot" ||
            fail 'boot package version has different contents from the previous snapshot'
    fi
fi
[[ $(pacman -Qp -- "$boot") == "reliefos-boot $boot_version" ]] ||
    fail 'boot package metadata disagrees with its filename'
boot_metadata=$(bsdtar -xOf "$boot" .PKGINFO) || fail 'cannot read boot package metadata'
mapfile -t boot_arches < <(printf '%s\n' "$boot_metadata" | sed -n 's/^arch = //p')
[[ ${#boot_arches[@]} == 1 && ${boot_arches[0]} == "$boot_arch" ]] ||
    fail 'boot package architecture disagrees with its filename'
if [[ $boot_arch == x86_64 ]]; then
    mapfile -t boot_runtime_dependencies < <(printf '%s\n' "$boot_metadata" |
        awk '/^depend = libreliefos([<>=]|$)/ {sub(/^depend = /, ""); print}')
    boot_dependency_pattern='^libreliefos>=([0-9][A-Za-z0-9._+]*)-([0-9]+(\.[0-9]+)?)$'
    [[ ${#boot_runtime_dependencies[@]} == 1 && ${boot_runtime_dependencies[0]} =~ $boot_dependency_pattern ]] ||
        fail 'boot package lacks a valid minimum runtime dependency'
    boot_runtime_version=${BASH_REMATCH[1]}-${BASH_REMATCH[2]}
    comparison=$(vercmp "$runtime_version" "$boot_runtime_version")
    [[ $comparison != -1 ]] || fail 'boot package requires a newer runtime'
fi
