#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
${CC:-cc} -std=c11 -Wall -Wextra -Werror \
    -iquote "${RELIEFOS_TEST_HEADERS:?missing exported headers}" \
    -iquote "$src/system/installer" \
    "$src/tests/host/test_ventoy_map.c" "$src/system/installer/ventoy-map.c" -o "$work/test"
"$work/test"
