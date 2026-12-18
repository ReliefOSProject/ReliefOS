#!/bin/bash
# Provision a signed Arch toolchain, then run the existing Kbuild as the caller.
set -euo pipefail

fail() {
    printf 'arch-root: %s\n' "$*" >&2
    exit 1
}

operation=$1
source_root=$2
requested_output=$3
profile=$4
container_output=/reliefos-build
recipe=$source_root/tools/build/arch-root.Dockerfile

for tool in docker git uname id nproc realpath sha256sum flock ls mkdir; do
    command -v "$tool" >/dev/null || fail "missing host tool: $tool (see Documentation/kbuild/building.rst)"
done
[[ $(uname -s):$(uname -m) == Linux:x86_64 ]] || fail 'an x86_64 Linux host is required'
uid=$(id -u)
gid=$(id -g)
[[ $uid != 0 ]] || fail 'run make as an ordinary user with Docker access, not via sudo'
jobs=${ARCH_JOBS:-$(nproc)}
[[ $jobs =~ ^[1-9][0-9]*$ ]] || fail 'ARCH_JOBS must be a positive integer'
[[ $profile == release || $profile == debug ]] || fail 'PROFILE must be release or debug'

endpoint=$(docker context inspect --format '{{.Endpoints.docker.Host}}') || fail 'cannot inspect the Docker context'
[[ $endpoint == unix:///* ]] || fail "a local Docker Unix socket is required (found $endpoint)"
engine=$(docker info --format '{{println .ServerVersion}}{{range .SecurityOptions}}{{println .}}{{end}}') || fail 'cannot reach Docker; check local daemon and socket permissions'
version=${engine%%$'\n'*}
[[ $version =~ ^([0-9]+)\. && ${BASH_REMATCH[1]} -ge 25 ]] || fail "Docker Engine 25 or later is required (found $version)"
case $engine in
    *name=rootless*|*name=userns*) fail 'Docker must preserve the caller UID/GID on bind mounts (rootless/userns-remap are not supported)' ;;
esac

valid_bind_path() {
    case $1 in
        *[!a-zA-Z0-9_./-]*) fail "unsupported bind path: $1" ;;
    esac
}

valid_bind_path "$source_root"
kernel=$source_root/kernel/reliefnt
[[ -f $kernel/Makefile && -e $kernel/.git ]] || fail 'initialize kernel/reliefnt with git submodule update --init --recursive'

# Git version queries also need the common dir of a linked worktree (and a
# separate gitdir for an absorbed submodule). Keep the checkout's absolute
# paths intact so .git files and core.worktree still resolve inside the root.
read_only=("$source_root")
add_read_only_mount() {
    local path mounted
    path=$(realpath -e -- "$1") || fail "cannot resolve Git storage: $1"
    valid_bind_path "$path"
    for mounted in "${read_only[@]}"; do
        [[ $path/ != "$mounted/"* ]] || return 0
    done
    read_only+=("$path")
}
for checkout in "$source_root" "$kernel"; do
    for kind in --git-common-dir --absolute-git-dir; do
        git_dir=$(git -C "$checkout" rev-parse --path-format=absolute "$kind") || fail "cannot resolve Git metadata for $checkout"
        add_read_only_mount "$git_dir"
    done
    # Shared clones can also borrow objects from other repositories. Git
    # resolves this list transitively, including relative alternate paths.
    object_stores=$(git -C "$checkout" count-objects -v) || fail "cannot inspect Git object stores for $checkout"
    while IFS= read -r line; do
        case $line in 'alternate: '*) add_read_only_mount "${line#alternate: }" ;; esac
    done <<< "$object_stores"
done

output=$(realpath -m -- "$requested_output")
[[ $output == "$(realpath -ms -- "$requested_output")" ]] || fail 'refusing a symlink in the output path'
valid_bind_path "$output"
[[ $output != / && $source_root/ != "$output/"* ]] || fail 'output cannot contain the source checkout'
if [[ $output/ == "$source_root/"* && $output != "$source_root/out/"* ]]; then
    fail 'in-tree output must be a directory below out/'
fi
for mounted in "${read_only[@]:1}" "$source_root/.git"; do
    [[ $output/ != "$mounted/"* && $mounted/ != "$output/"* ]] || fail 'output cannot overlap Git metadata'
done

marker=$output/.reliefos-arch-root
owner="reliefos-arch-root version=1 root=$source_root"
check_output() {
    [[ ! -L $marker ]] || fail 'refusing a symlinked Arch output marker'
    if [[ -f $marker ]]; then
        [[ $(<"$marker") == "$owner" ]] || fail 'output belongs to another Arch build checkout'
    elif [[ -e $output ]]; then
        local contents
        [[ -d $output ]] || fail "output is not a directory: $output"
        contents=$(ls -A -- "$output") || fail "cannot inspect output: $output"
        [[ -z $contents ]] || fail "output is not an empty or owned Arch build directory: $output"
    fi
}
check_output
if [[ $operation == doctor ]]; then
    printf 'arch-root: host ready (UID:GID %s:%s, output %s)\n' "$uid" "$gid" "$output"
    exit 0
fi
case $operation in
    fetch|fetch-check|build|kernel|all|release|runtime|userland) ;;
    rpr-testing|rootfs|image|installer|pages)
        [[ -f $marker ]] || fail 'this operation requires an existing output; run make build first'
        ;;
    *) fail "unknown operation: $operation" ;;
esac
if [[ $operation == release ]]; then
    sh "$source_root/tools/build/reliefnt-release-guard.sh" "$source_root" "$kernel" kernel/reliefnt
fi
if [[ $operation == all || $operation == release ]]; then
    : "${RPR_GNUPGHOME:?set a dedicated signing home, or use make build for unsigned packages}"
    : "${RPR_SIGNING_FINGERPRINT:?select an explicit full signing fingerprint}"
fi

recipe_id=$(sha256sum "$recipe")
image=reliefos-arch-build:${recipe_id%% *}
if ! docker image inspect "$image" >/dev/null 2>&1; then
    [[ $operation == fetch ]] || fail "toolchain image is missing; run make O=$requested_output fetch"
    base_registry=()
    case ${ARCH_BASE_REGISTRY:-} in
        '') ;;
        docker.io|docker.1ms.run) base_registry=(--build-arg "ARCH_BASE_REGISTRY=$ARCH_BASE_REGISTRY") ;;
        *) fail 'ARCH_BASE_REGISTRY must be docker.io or docker.1ms.run' ;;
    esac
    # Dockerfile on stdin: no checkout, credentials, or build output in the context.
    # The registry is only a transport; both choices use the same pinned content.
    docker build --platform=linux/amd64 --tag "$image" "${base_registry[@]}" - < "$recipe"
fi

mkdir -p -- "$output"
# This lock lives on the host and spans the container invocation. The native
# Kbuild locks inside the root still own the inner Make invocations.
exec 9< "$output"
flock -n 9 || fail "output is already in use: $output"
check_output
if [[ ! -f $marker ]]; then
    printf '%s\n' "$owner" > "$marker"
fi
sign_repository() {
    bash "$source_root/tools/build/arch-rpr-sign.sh" "$source_root" "$output" "$image" "$uid:$gid"
}
assemble_rootfs() {
    bash "$source_root/tools/build/arch-rootfs.sh" "$source_root" "$output" "$image" "$engine"
}
assemble_image() {
    bash "$source_root/tools/build/arch-image.sh" "$source_root" "$output" "$image" "$uid" "$gid"
}
assemble_installer() (
    export ARCH_DESKTOP=installer
    assemble_rootfs
    assemble_image
)
assemble_pages() {
    bash "$source_root/tools/build/site.sh" "$source_root" "$output"
}
case $operation in
    rpr-testing) sign_repository; exit ;;
    rootfs) assemble_rootfs; exit ;;
    image) assemble_image; exit ;;
    installer) assemble_installer; exit ;;
    pages) assemble_pages; exit ;;
esac

mounts=()
for path in "${read_only[@]}"; do
    mounts+=(--mount "type=bind,src=$path,dst=$path,readonly,bind-recursive=disabled")
done
mounts+=(--mount "type=bind,src=$output,dst=$container_output,bind-recursive=disabled")

case $operation in
    fetch) network=bridge; goal=reliefnt-fetch ;;
    fetch-check) network=bridge; goal=reliefnt-fetch-check ;;
    build|kernel|all|release) network=none; goal=kernel ;;
    userland|runtime) network=none; goal= ;;
esac

kernel_version_args=()
kernel_sequence=
if [[ $network == none ]]; then
    epoch=${SOURCE_DATE_EPOCH:-$(git -C "$source_root" show -s --format=%ct HEAD)}
    [[ $epoch =~ ^[0-9]+$ ]] || fail 'SOURCE_DATE_EPOCH must be a nonnegative integer'
    epoch=${epoch#"${epoch%%[!0]*}"}
    epoch=${epoch:-0}
    export SOURCE_DATE_EPOCH=$epoch
    kernel_epoch=${KERNEL_SOURCE_DATE_EPOCH:-$(git -C "$kernel" show -s --format=%ct HEAD)}
    [[ $kernel_epoch =~ ^[0-9]+$ ]] || fail 'KERNEL_SOURCE_DATE_EPOCH must be a nonnegative integer'
    kernel_epoch=${kernel_epoch#"${kernel_epoch%%[!0]*}"}
    kernel_epoch=${kernel_epoch:-0}
    export KERNEL_SOURCE_DATE_EPOCH=$kernel_epoch
    kernel_version_args=("SOURCE_DATE_EPOCH=$epoch" "KERNEL_SOURCE_DATE_EPOCH=$kernel_epoch")
    kernel_sequence=${RELIEFOS_KERNEL_PACKAGE_SEQUENCE:-}
    if [[ -z $kernel_sequence ]]; then
        [[ $(git -C "$source_root" rev-parse --is-shallow-repository) == false ]] ||
            fail 'a shallow checkout needs RELIEFOS_KERNEL_PACKAGE_SEQUENCE for the kernel package'
        kernel_sequence=$(git -C "$source_root" rev-list --first-parent --count HEAD)
    fi
    [[ $kernel_sequence =~ ^[1-9][0-9]*$ ]] || fail 'RELIEFOS_KERNEL_PACKAGE_SEQUENCE must be a positive integer without leading zeros'
fi

run_in_root() {
    docker run --rm --pull=never --platform=linux/amd64 --read-only \
        --cap-drop=ALL --security-opt=no-new-privileges \
        --tmpfs /tmp:rw,nosuid,nodev,mode=1777 --env HOME=/tmp --env GIT_OPTIONAL_LOCKS=0 \
        --env SOURCE_DATE_EPOCH --env KERNEL_SOURCE_DATE_EPOCH --env V --env "RELIEFOS_KERNEL_PACKAGE_SEQUENCE=$kernel_sequence" \
        --user "$uid:$gid" --network "$network" \
        "${mounts[@]}" --workdir "$source_root" "$image" "$@"
}

native_make() {
    run_in_root make --no-print-directory -j"$jobs" O="$container_output" ARCH=x86_64 PROFILE="$profile" \
        RELIEFNT_O="$container_output/reliefnt" RELIEFNT_CACHE="$container_output/downloads/reliefnt" \
        "${kernel_version_args[@]}" "$@"
}
if [[ $operation == kernel ]]; then
    native_make kernel "$container_output/host/bin/reliefos-kernel-tools"
    run_in_root bash "$source_root/tools/build/arch-kernel.sh" "$source_root" "$container_output"
    exit
fi
if [[ -n $goal ]]; then native_make "$goal"; fi

if [[ $network == bridge ]]; then
    native_make "$container_output/host/bin/reliefos-deps"
    verify=()
    if [[ $operation == fetch-check ]]; then verify=(--verify-only); fi
    for inputs in grub application-sources; do
        run_in_root sh "$source_root/tools/build/fetch.sh" --deps "$container_output/host/bin/reliefos-deps" \
            --lock "$source_root/configs/$inputs.lock.json" --cache "$container_output/downloads/$inputs" "${verify[@]}"
    done
    run_in_root bash "$source_root/tools/build/arch-ntfs.sh" "$operation" "$source_root" "$container_output" "$profile" "$jobs"
    xj380layer=$source_root/third_party/xj380layer
    [[ -f $xj380layer/Makefile ]] || fail 'initialize third_party/xj380layer with git submodule update --init'
    xj380_goal=fetch
    if [[ $operation == fetch-check ]]; then xj380_goal=fetch-check; fi
    run_in_root make --no-print-directory -C "$xj380layer" \
        O="$container_output/arch-package/xj380layer" "$xj380_goal"
    if [[ $operation == fetch-check ]]; then exit; fi
    for input in paru desktop; do
        run_in_root bash "$source_root/tools/build/arch-$input.sh" fetch "$source_root" "$container_output" "$jobs"
    done
    exit
fi

run_in_root bash "$source_root/tools/build/arch-libreliefos.sh" "$source_root" "$container_output" "$profile" "$jobs"
if [[ $operation == runtime ]]; then exit; fi
native_make "$container_output/host/bin/reliefos-deps"
run_in_root bash "$source_root/tools/build/arch-ntfs.sh" build "$source_root" "$container_output" "$profile" "$jobs"
run_in_root bash "$source_root/tools/build/arch-apps.sh" "$source_root" "$container_output" "$profile" "$jobs"
if [[ $operation == userland ]]; then exit; fi

# The slot verifier and regular-file BIOS embedding must use the maintained
# GRUB adaptations on both firmware platforms.
native_make tools grub-host grub-efi
for input in paru desktop; do
    run_in_root bash "$source_root/tools/build/arch-$input.sh" build "$source_root" "$container_output" "$jobs"
done
run_in_root bash "$source_root/tools/build/arch-filesystem.sh" "$source_root" "$container_output"
run_in_root bash "$source_root/tools/build/arch-kernel.sh" "$source_root" "$container_output"
run_in_root bash "$source_root/tools/build/arch-boot.sh" "$source_root" "$container_output" "$profile" "$jobs"
if [[ $operation == all || $operation == release ]]; then
    sign_repository
    # Always use the just-published generation for a composite build.
    unset RPR_SNAPSHOT
    assemble_rootfs
    assemble_image
    assemble_installer
fi
if [[ $operation == release ]]; then assemble_pages; fi
