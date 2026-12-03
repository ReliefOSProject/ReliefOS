#!/usr/bin/env bash
# Transfer the tested unsigned packages and installer tools within this CI run.
set -euo pipefail
operation=${1:?pack or restore required}
output=$(realpath -e -- "${2:?Arch build output required}")
handoff=$(realpath -m -- "${3:?artifact directory required}")
commit=$(git rev-parse --verify HEAD)
fail() { printf 'pages-inputs: %s\n' "$*" >&2; exit 1; }
[[ ${GITHUB_SHA:-$commit} == "$commit" ]] || fail 'checkout differs from the workflow commit'
[[ -f $output/.reliefos-arch-root ]] || fail 'Arch build output is not initialized'

case $operation in
    pack)
        mkdir -p -- "$handoff"
        cd -- "$output"
        shopt -s nullglob
        packages=(packages/arch/*.pkg.tar.zst)
        pointers=(packages/arch/*-current)
        (( ${#packages[@]} && ${#pointers[@]} )) || fail 'the package set is empty'
        for file in "${packages[@]}" "${pointers[@]}"; do
            [[ -s $file && -f $file && ! -L $file ]] || fail "invalid package input $file"
        done
        tar -cf "$handoff/inputs.tar" -- "${packages[@]}" "${pointers[@]}" \
            host/bin/reliefos-kernel-tools grub-host/bin grub-host/lib/grub/i386-pc \
            grub-efi/bin/grub-mkstandalone grub-efi/lib/grub/x86_64-efi
        sha256sum < "$handoff/inputs.tar" > "$handoff/inputs.sha256"
        printf '%s\n' "$commit" > "$handoff/source-commit"
        ;;
    restore)
        [[ $(<"$handoff/source-commit") == "$commit" ]] || fail 'build artifact belongs to a different commit'
        digest=$(sha256sum < "$handoff/inputs.tar")
        [[ $digest == "$(<"$handoff/inputs.sha256")" ]] || fail 'build artifact checksum mismatch'
        tar -xf "$handoff/inputs.tar" --no-same-owner -C "$output"
        ;;
    *) fail "unknown action $operation" ;;
esac
