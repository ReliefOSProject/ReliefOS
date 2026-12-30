#!/bin/sh
# Stage the shared Plymouth theme.
set -eu
source_root=$1
root=$2
source=$source_root/system/plymouth
theme=$root/usr/share/plymouth/themes/reliefos

install -d "$theme"
install -m644 "$source_root/logo.png" "$source/reliefos.plymouth" \
    "$source/reliefos.script" "$source/progress.png" "$theme/"
