#!/bin/bash
# Start the normal system and run the test copied from the disposable disk.
set -euo pipefail
exec > /dev/console 2>&1
trap 'printf "[arch-test] failed line=%s status=%s\n" "$LINENO" "$?"' ERR

action=
for argument in $(</proc/cmdline); do
    case $argument in
        reliefos.test=*) action=${argument#reliefos.test=} ;;
    esac
done

if [[ ${1-} != copied ]]; then
    target=multi-user.target
    # The package transaction and new-kernel checks exercise the desktop too.
    # The remaining upgrade phases only require services and GRUB slot state.
    if [[ $action != previous && $action != unconfirmed && $action != fallback &&
          -L /etc/systemd/system/graphical.target.wants/ly@tty1.service ]]; then
        target=graphical.target
    fi
    systemctl start "$target"
    systemctl is-active --quiet "$target"
    printf '[arch-test] target=%s active\n' "$target"
    mkdir -p /run/arch-fixture
    cp -a /run/archcheck/. /run/arch-fixture/
    exec bash /run/arch-fixture/entry.sh copied
fi

# The running script now lives on tmpfs, allowing the VirtIO module to unload.
umount /run/archcheck
case $action in
    systemd)
        bash /run/arch-fixture/check.sh
        if [[ -f /run/arch-fixture/extra.sh ]]; then
            cd /run/arch-fixture
            bash ./extra.sh
            printf '[arch-test] custom checks complete\n'
        fi
        ;;
    upgrade|new|previous|unconfirmed|fallback)
        exec bash /run/arch-fixture/upgrade.sh "$action" ;;
    *) printf '[arch-test] failed unknown action=%s\n' "$action"; exit 1 ;;
esac
