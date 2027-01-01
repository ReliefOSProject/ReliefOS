#!/bin/sh
# Stage the shared Plymouth theme and distribution policy.
set -eu
source_root=$1
root=$2
source=$source_root/system/plymouth
theme=$root/usr/share/plymouth/themes/reliefos

install -d "$theme"
install -m644 "$source_root/logo.png" "$source/reliefos.plymouth" \
    "$source/reliefos.script" "$source/progress.png" "$theme/"
install -Dm644 "$source/plymouthd.defaults" "$root/usr/share/reliefos/plymouth/plymouthd.defaults"
install -Dm755 -t "$root/usr/lib/reliefos" "$source/plymouth-start" "$source/plymouth-ready"
for dropin in "$source"/systemd/*.conf; do
    unit=${dropin##*/}
    install -Dm644 "$dropin" "$root/usr/lib/systemd/system/${unit%.conf}.service.d/50-reliefos.conf"
done
for unit in plymouth-halt plymouth-kexec plymouth-poweroff plymouth-reboot; do
    mode=shutdown
    if [ "$unit" = plymouth-reboot ]; then mode=reboot; fi
    destination=$root/usr/lib/systemd/system/$unit.service.d/50-reliefos.conf
    install -Dm644 "$source/shutdown.conf" "$destination"
    sed "s/@MODE@/$mode/g" "$source/shutdown.conf" > "$destination"
done
