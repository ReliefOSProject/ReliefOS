#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
export TMPDIR="$src/out/tmp"
mkdir -p "$TMPDIR"
work=$(mktemp -d "$TMPDIR/network-controller.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${HOSTCXX:-c++} -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -fno-sanitize-recover=all -g \
    -I"$src/userland/apps/network-controller" \
    "$src/tools/tests/network_controller_test.cpp" \
    "$src/userland/apps/network-controller/model.cpp" -o "$work/model"
"$work/model"
${HOSTCXX:-c++} -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -fno-sanitize-recover=all -g \
    -I"$src/userland/apps/network-controller" \
    "$src/tools/tests/network_controller_config_test.cpp" \
    "$src/userland/apps/network-controller/model.cpp" \
    "$src/userland/apps/network-controller/config.cpp" -o "$work/config"
mkdir "$work/etc"
"$work/config" "$work/etc"
${HOSTCXX:-c++} -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -fno-sanitize-recover=all -g \
    -I"$src/userland/apps/network-controller" \
    "$src/tools/tests/network_controller_supplicant_test.cpp" \
    "$src/userland/apps/network-controller/model.cpp" \
    "$src/userland/apps/network-controller/supplicant.cpp" -o "$work/supplicant"
"$work/supplicant" "$work"
${HOSTCXX:-c++} -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -fno-sanitize-recover=all -g \
    -I"$src/userland/apps/network-controller" \
    "$src/tools/tests/network_controller_wifi_status_test.cpp" \
    "$src/userland/apps/network-controller/wifi_status.cpp" -o "$work/wifi-status"
"$work/wifi-status"
${HOSTCXX:-c++} -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -I"$src/userland/apps/network-controller" -c \
    "$src/userland/apps/network-controller/wifi_icon.cpp" -o "$work/wifi-icon.o"
