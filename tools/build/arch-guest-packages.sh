#!/bin/bash
# Package targets shared by the Arch rootfs assembler and the online installer.

reliefos_guest_packages() {
    local desktop=$1 name
    local_packages=(reliefos-filesystem libreliefos paru reliefos-testing-keyring reliefos-kernel reliefos-boot)
    official_packages=(core/base core/systemd core/systemd-sysvcompat core/dbus-broker-units extra/dracut)
    case $desktop in
        icewm|xfce)
            local_packages+=(reliefos-desktop reliefos-calc reliefos-fileman reliefos-osver reliefos-packages
                reliefos-imageview reliefos-minesweeper reliefos-paint reliefos-relieftodo
                reliefos-reliefcapture reliefos-reliefclipboard reliefos-reliefexcel reliefos-reliefppt
                reliefos-reliefword)
            ;;
        installer)
            local_packages+=(reliefos-installer)
            official_packages+=(core/grub extra/xorg-server extra/xorg-xinit extra/xorg-xauth
                extra/xf86-video-fbdev extra/xf86-input-evdev extra/ttf-dejavu)
            ;;
        console) ;;
        *) return 2 ;;
    esac
    if [[ $desktop != installer ]]; then official_packages+=(core/sudo); fi
    if [[ $desktop == xfce ]]; then
        official_packages+=(extra/xfce4-session extra/xfwm4 extra/xfdesktop extra/xfce4-panel
            extra/xfce4-settings extra/xfce4-appfinder extra/thunar)
    fi
    guest_packages=("${official_packages[@]}")
    for name in "${local_packages[@]}"; do guest_packages+=("rpr/$name"); done
}
