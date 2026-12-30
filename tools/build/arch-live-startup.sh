#!/bin/bash
# Build the tmpfs working tree for an offline live session.
set -euo pipefail
umask 022
root=$1 startup=$2
stage=/run/reliefos-live-startup
lower=/run/reliefoslive
epoch=${SOURCE_DATE_EPOCH:?missing reproducible build epoch}
mkdir -p "$root$stage"/{usr/bin,usr/lib}
chmod --reference="$root" "$root$stage"

# Resolve the starting executables and their ELF dependencies in the target
# root. Loadable helpers need separate entries because ldd cannot find them.
# shellcheck disable=SC2016
chroot "$root" /usr/bin/bash -e -c '
    shopt -s nullglob
    udev_helpers=()
    for helper in /usr/lib/udev/*; do
        if [[ -f $helper && -x $helper ]]; then udev_helpers+=("$helper"); fi
    done
    /usr/lib/dracut/dracut-install -D "$1" -l -a \
        /usr/lib/systemd/systemd /usr/lib/systemd/systemd-* \
        /usr/lib/systemd/system-generators/* /usr/lib/systemd/system-shutdown/* \
        /usr/lib/libnss_*.so.2 /usr/lib/security/pam_*.so \
        /usr/lib/plymouth/*.so /usr/lib/plymouth/renderers/*.so \
        /usr/lib/Xorg /usr/lib/xorg/modules/*/*.so /usr/lib/xorg/modules/*.so \
        /usr/bin/{bash,zsh,kmod,mount,umount,mountpoint,blkid,lsblk,findmnt,dmesg} \
        /usr/bin/{cat,chmod,cmp,cp,cut,head,install,ln,ls,mkdir,mv,readlink,realpath,rm,sleep,tail,timeout} \
        /usr/bin/{awk,find,grep,sed,agetty,login,sulogin,udevadm,systemctl,journalctl,systemd-tmpfiles,systemd-sysusers,ldconfig} \
        /usr/bin/{dbus-broker-launch,dbus-broker,dbus-run-session,dbus-daemon} \
        /usr/bin/{st,xinit,xauth,xkbcomp,icewm,icewm-session,icewmbg,icewmhint,plymouth,plymouthd} \
        /usr/bin/{installer,taskmgr,network-controller,wpa_supplicant,wpa_cli,ip,iw,iwctl,pacman,pacman-key} \
        /usr/lib/iwd/iwd \
        /usr/bin/{reliefdriver,sudo,modprobe,modinfo,rmmod} \
        /usr/bin/{gpg,gpg-agent,gpgconf,gpgv} "${udev_helpers[@]}"
' bash "$stage"
mv -- "$root$stage" "$startup"

shopt -s dotglob nullglob
for entry in "$root"/*; do
    case ${entry##*/} in
        dev|proc|sys|run|tmp|usr|opt) ;;
        *) cp -a -- "$entry" "$startup/" ;;
    esac
done
mkdir -p "$startup"/{dev,proc,sys,run,tmp}
chmod 1777 "$startup/tmp"

# The installer opens each available time zone when building its selector.
# Stage the zone database to serve those reads from tmpfs.
for directory in \
    usr/lib/{environment.d,locale,modprobe.d,modules,plymouth,security,sysusers.d,systemd,tmpfiles.d,udev,xorg,zsh} \
    usr/libexec \
    usr/share/{ca-certificates,dbus-1,factory,fontconfig,hwdata,icewm,plymouth,reliefos,systemd,terminfo,X11,xkeyboard-config-2,zoneinfo,zsh} \
    usr/share/fonts/{encodings,misc,TTF}; do
    [[ -d $root/$directory ]] || continue
    mkdir -p "$startup/$directory"
    cp -a -- "$root/$directory/." "$startup/$directory/"
done

# The target's cached initramfs is needed only during installation.
mkdir -p "$startup/usr/lib/reliefos"
for entry in "$root/usr/lib/reliefos/"*; do
    [[ ${entry##*/} == installer-initramfs ]] && continue
    cp -a -- "$entry" "$startup/usr/lib/reliefos/"
done

# Keep original aliases and point each remaining subtree or file at the
# complete SquashFS. Large optional programs and fonts stay on the medium.
link_live_files() {
    local entry relative destination
    for entry in "$1"/*; do
        relative=${entry#"$root"}
        destination=$startup$relative
        if [[ -d $entry && ! -L $entry && -d $destination && ! -L $destination ]]; then
            link_live_files "$entry"
        elif [[ ! -e $destination && ! -L $destination ]]; then
            if [[ -L $entry ]]; then
                cp -P -- "$entry" "$destination"
            else
                ln -s -- "$lower$relative" "$destination"
            fi
        fi
    done
}
link_live_files "$root/usr"
mkdir -p "$startup/opt"
if [[ -d $root/opt ]]; then link_live_files "$root/opt"; fi

# Carry forward stamps from verified package hooks using the archive's mtime.
if [[ -s $startup/etc/.updated && -s $startup/var/.updated ]]; then
    for directory in etc var; do
        printf 'TIMESTAMP_NSEC=%s000000000\n' "$epoch" > "$startup/$directory/.updated"
    done
fi
