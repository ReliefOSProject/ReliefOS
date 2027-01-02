#!/bin/bash
# Package targets shared by the Arch rootfs assembler and the offline installer.

# Read the shared package set relative to this file: the same two files are
# used by makepkg, the build root, and the live installer.
reliefos_application_packages() {
    local selected=${1:-all} app package profile runtime origin extra
    local manifest=${BASH_SOURCE[0]%/*}/arch-applications.list
    application_packages=()
    glibc_only_packages=()
    while read -r app package profile runtime origin extra; do
        case $app in ""|\#*) continue ;; esac
        [[ $app =~ ^[a-z][a-z0-9-]*$ && $package =~ ^reliefos-[a-z][a-z0-9-]*$ && -z $extra ]] || return 2
        case $profile in base|desktop|installer|optional) ;; *) return 2 ;; esac
        case $runtime in ''|glibc) ;; *) return 2 ;; esac
        case $origin in ''|submodule|script) ;; *) return 2 ;; esac
        if [[ $selected == all || $selected == "$profile" ]]; then
            application_packages+=("$package")
            if [[ $runtime == glibc ]]; then glibc_only_packages+=("$package"); fi
        fi
    done < "$manifest" || return 2
    (( ${#application_packages[@]} ))
}

reliefos_guest_packages() {
    local desktop=$1 xj380layer=${2-0} name
    local -a application_packages glibc_only_packages
    case $xj380layer in 0|1) ;; *) return 2 ;; esac
    reliefos_application_packages base || return
    local_packages=(reliefos-filesystem libreliefos paru reliefos-keyring reliefos-kernel reliefos-boot reliefos-ntfs "${application_packages[@]}")
    official_packages=(core/base core/bash extra/zsh core/systemd core/systemd-sysvcompat core/dbus-broker-units
        core/linux-firmware-intel core/iw core/wpa_supplicant extra/iwd extra/dracut extra/ntfs-3g)
    case $desktop in
        icewm|xfce)
            reliefos_application_packages desktop || return
            local_packages+=(reliefos-desktop xf86-video-fbdev xf86-input-evdev xf86-input-libinput "${application_packages[@]}")
            official_packages+=(extra/ly extra/plymouth ladybird/ladybird)
            ;;
        installer)
            reliefos_application_packages installer || return
            local_packages+=(reliefos-st reliefos-fileman reliefos-taskmgr reliefos-reliefshare reliefos-network-controller reliefos-hello reliefos-settings reliefos-osver
                xf86-video-fbdev xf86-input-evdev xf86-input-libinput "${application_packages[@]}")
            official_packages+=(core/coreutils core/pacman core/less extra/busybox extra/strace extra/squashfuse extra/pv)
            # FLTK creates core X11 cursors from the cursor font. TTF fonts
            # alone do not supply it, even when the WM's pointer is visible.
            official_packages+=(core/grub extra/icewm extra/plymouth extra/xorg-server extra/xorg-xinit extra/xorg-xauth extra/xorg-fonts-misc
                extra/ttf-dejavu extra/shared-mime-info ladybird/ladybird)
            ;;
        console) ;;
        *) return 2 ;;
    esac
    if [[ $desktop != installer ]]; then official_packages+=(core/sudo); fi
    if [[ $desktop == xfce ]]; then
        official_packages+=(extra/xfce4-session extra/xfwm4 extra/xfdesktop extra/xfce4-panel
            extra/xfce4-settings extra/xfce4-appfinder extra/thunar)
    fi
    if [[ $xj380layer == 1 ]]; then local_packages+=(reliefos-xj380layer); fi
    guest_packages=("${official_packages[@]}")
    for name in "${local_packages[@]}"; do guest_packages+=("rpr/$name"); done
}
