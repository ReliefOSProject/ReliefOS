#!/bin/bash
# Stage a namespaced development view for both the build and the pacman package.
set -euo pipefail
export LC_ALL=C
source_root=$1
kernel_include=$2
stage=$3
emit=$4
include=$stage/include

mkdir -p "$include/reliefos/uapi/linux"
manifest=$(mktemp "$stage/.headers.XXXXXXXX")
trap 'rm -f -- "$manifest" "$manifest.present" "$manifest.sorted"' EXIT

# A redirected include stays local to this SDK. Public Linux headers continue
# to belong to Arch, including the canonical ioctl encoding in <sys/ioctl.h>.
stage_header() {
    local source=$1 relative=$2
    sed -E 's@^#include <linux/(fcntl|mman|signal|termios)\.h>$@#include <reliefos/uapi/linux/\1.h>@;
            s@^#include <linux/ioctl\.h>$@#include <sys/ioctl.h>@' "$source" |
        "$emit" --output "$include/$relative"
    printf '%s\n' "$relative" >> "$manifest"
}
for name in fcntl mman signal termios; do
    stage_header "$kernel_include/linux/$name.h" "reliefos/uapi/linux/$name.h"
done
for source in "$kernel_include"/reliefos/*.h "$source_root"/include/reliefos/*.{h,inc} \
              "$source_root"/userland/runtime/include/reliefos/*.h; do
    case ${source##*/} in
        audio_control.h|audio_test.h) continue ;; # separately built audio component
    esac
    stage_header "$source" "reliefos/${source##*/}"
done
sort -u "$manifest" > "$manifest.sorted"
find "$include" -type f -printf '%P\n' | sort > "$manifest.present"
comm -23 "$manifest.present" "$manifest.sorted" | (cd "$include" && xargs -r rm -f --)
"$emit" --input "$manifest.sorted" --output "$stage/headers.list"
