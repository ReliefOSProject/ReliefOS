#!/bin/bash
# Exercise the real pacman transaction in the prepared Arch build image.
set -euo pipefail
source_root=$(realpath -e -- "$(dirname -- "$0")/../..")
recipe_id=$(sha256sum "$source_root/tools/build/arch-root.Dockerfile")
image=${ARCH_TEST_IMAGE:-reliefos-arch-build:${recipe_id%% *}}
docker run --rm -i --pull=never --platform=linux/amd64 --read-only --network=none \
    --cap-add=SYS_ADMIN \
    --security-opt seccomp=unconfined --security-opt apparmor=unconfined \
    --tmpfs /tmp:rw,exec,nosuid,nodev,mode=1777 \
    --mount "type=bind,src=$source_root,dst=/src,readonly,bind-recursive=disabled" \
    --workdir /src "$image" bash -s <<'CHECK'
set -Eeuo pipefail
export PKG_CONFIG_PATH=/usr/lib/mbedtls3/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}
prune_work=$(mktemp -d /tmp/reliefos-prune-cli.XXXXXXXX)
trap 'rm -rf -- "$prune_work"' EXIT
crypto_flags_text=$(pkg-config --cflags --libs 'mbedcrypto >= 3' 'mbedcrypto < 4')
read -r -a crypto_flags <<< "$crypto_flags_text"
sources=()
for name in kernel_bundle_io kernel_bundle_check kernel_bundle_slots \
            kernel_bundle_publish kernel_bundle_sync kernel_bundle_retain bootloader_publish; do
    sources+=("userland/runtime/src/$name.c")
done
cc -std=gnu11 -D_GNU_SOURCE -O1 -g -Wall -Wextra -Werror \
    -Wl,--wrap=uname -Wl,-rpath,/usr/lib/mbedtls3 \
    -I userland/runtime/include \
    userland/apps/kernelbundle/main.c tests/host/kernel_bundle_cli_environment.c \
    "${sources[@]}" userland/runtime/shared/boot_slots.c \
    "${crypto_flags[@]}" -o "$prune_work/kernel-bundle"
# Retain the container's proc mount authority while creating a private
# mount/PID namespace for the disposable pacman root.
unshare --mount --pid --fork \
    bash tests/integration/arch-kernel-prune.sh \
    "$prune_work/kernel-bundle" \
    "$PWD/packages/arch/reliefos-boot/reliefos-kernel-prune"
CHECK
