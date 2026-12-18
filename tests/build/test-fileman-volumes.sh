#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-$src/out/tmp}/fileman-volumes.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${HOSTCXX:-c++} -std=c++17 -D_GNU_SOURCE -Wall -Wextra -Werror \
    -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -idirafter "$src/userland/runtime/include" -I"$src/userland/apps/fileman" \
    "$src/tests/host/test_fileman_volumes.cpp" \
    "$src/userland/apps/fileman/volumes.cpp" -o "$work/test"
"$work/test"

cat > "$work/blockdev-stub.cpp" <<'EOF'
#include <errno.h>
#include <stdint.h>
extern "C" int reliefos_block_probe_filesystem(const char *, uint32_t *) { return -ENOSYS; }
extern "C" int reliefos_block_mount_ntfs_readonly(int, const char *, uint32_t, uint32_t) { return -ENOSYS; }
EOF
${HOSTCXX:-c++} -std=c++17 -D_GNU_SOURCE -Wall -Wextra -Werror \
    -fno-exceptions -fno-rtti -idirafter "$src/userland/runtime/include" \
    "$src/userland/apps/fileman-volume-helper/main.cpp" \
    "$src/userland/apps/fileman/volumes.cpp" "$work/blockdev-stub.cpp" -o "$work/helper"
expect_status() {
    expected=$1
    shift
    if "$work/helper" "$@" > "$work/output"; then status=0; else status=$?; fi
    test "$status" -eq "$expected"
}
expect_status 2
expect_status 2 mount sdb1 42 extra
expect_status 2 shell sdb1 42
expect_status 2 mount ../sdb1 42
expect_status 2 mount sdb1 0
expect_status 2 eject sdb1 18446744073709551616
if test "$(id -u)" -ne 0; then
    expect_status 1 mount sdb1 42
    printf 'ERROR\t1\n' > "$work/expected"
    cmp "$work/expected" "$work/output"
fi
printf '%s\n' 'PASS volume helper rejects unsafe requests and requires root'
