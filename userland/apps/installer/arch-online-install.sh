#!/bin/bash
# Install into the mounted destination using the live media's signing policy.
set -euo pipefail
export LC_ALL=C PATH=/usr/bin:/usr/sbin
umask 022

fail() { printf 'installer: %s\n' "$*" >&2; exit 1; }

# libalpm retains partially downloaded archives in the selected cache.
retry() {
    local attempt
    for attempt in 1 2 3; do
        if "$@"; then return 0; fi
        (( attempt == 3 )) || sleep "$attempt"
    done
    return 1
}

mode=$1 work=$2 desktop=$3 mirror=$4
[[ $EUID == 0 && -d $work && ! -L $work ]] || fail 'invalid installer state directory'
case $desktop in icewm|xfce|console) ;; *) fail 'invalid desktop profile' ;; esac
# The installer package places this shared build input at the guest path.
# shellcheck source=/dev/null
source /usr/libexec/reliefos/arch-guest-packages
declare -a guest_packages local_packages
reliefos_guest_packages "$desktop"

rpr_config=/etc/pacman.d/reliefos-rpr.conf
rpr_key=/usr/share/pacman/keyrings/reliefos-testing.gpg
root=${5-}
zone=$7
case $zone in ''|/*|*..*|*[!a-zA-Z0-9_+/-]*) fail 'invalid time zone' ;; esac
pacman=(/usr/bin/pacman --config "$work/pacman.conf" --gpgdir /etc/pacman.d/gnupg
    --noconfirm --color never)

case $mode in
    prepare)
        [[ -s $rpr_config && -s $rpr_key ]] || fail 'missing signed RPR configuration'
        grep -Eq '^Server = https?://[^[:space:]]+$' "$rpr_config" || fail 'RPR server must be online'
        [[ -f /usr/share/zoneinfo/$zone && $(head -c 4 -- "/usr/share/zoneinfo/$zone") == TZif ]] ||
            fail 'unknown time zone'
        install -d -m 700 -- "$work/verify" "$work/db" "$work/cache"
        case $mirror in
            automatic) cp -- /etc/pacman.d/mirrorlist "$work/mirrorlist" ;;
            geo) printf '%s\n' 'Server = https://geo.mirror.pkgbuild.com/$repo/os/$arch' > "$work/mirrorlist" ;;
            *) fail 'invalid Arch mirror policy' ;;
        esac
        cat > "$work/pacman.conf" <<CONF
[options]
Architecture = x86_64
SigLevel = Required DatabaseOptional TrustedOnly
DisableDownloadTimeout
ParallelDownloads = 5

Include = $rpr_config

[core]
Include = $work/mirrorlist

[extra]
Include = $work/mirrorlist
CONF
        /usr/libexec/reliefos/pacman-keyring
        pacman+=(--dbpath "$work/db" --cachedir "$work/cache" --logfile "$work/pacman.log")
        retry "${pacman[@]}" -Sy || fail 'could not synchronize package databases'
        # Even an Arch signing key trusted by pacman cannot sign the RPR index.
        gpgv --homedir "$work/verify" --keyring "$rpr_key" -- \
            "$work/db/sync/rpr.db.sig" "$work/db/sync/rpr.db"
        "${pacman[@]}" -Sp --print-format 'size=%s' "${guest_packages[@]}" > "$work/package-sizes"
        # Sync-mode %s is the download size. Reserve additional space for
        # extraction, retained downloads, package metadata and dracut.
        awk '/^size=[0-9]+$/ { bytes += substr($0, 6); packages++ }
             END {
                 if (!packages || !bytes || bytes > 1000000000000) exit 1
                 printf "%.0f\n", 4 * bytes + 536870912
             }' "$work/package-sizes" > "$work/root-bytes"
        ;;
    install|configure)
        [[ $root == /* && -d $root && ! -L $root && $root != / ]] || fail 'invalid target'
        mountpoint -q -- "$root" || fail 'target root is not mounted'
        mountpoint -q -- "$root/boot" || fail 'target boot directory is not mounted'
        [[ -s $work/root-bytes ]] || fail 'package preflight must run first'
        mkdir -p -- "$root"/{dev,proc,run,sys,var/lib/pacman}
        mounted=()
        target_keyring_started=0
        cleanup_mounts() {
            local i status=0
            # GnuPG daemons can retain /dev/null in this target. Stop only
            # daemons from the target pacman home while its mounts are live.
            if (( target_keyring_started )); then
                chroot "$root" /usr/bin/gpgconf --homedir /etc/pacman.d/gnupg --kill all || status=1
            fi
            for ((i=${#mounted[@]}-1; i>=0; i--)); do
                umount -- "${mounted[i]}" || status=1
            done
            return "$status"
        }
        mount_target() {
            local fs=$1 options=$2 name=$3
            mount -t "$fs" -o "$options" "$fs" "$root/$name"
            mounted+=("$root/$name")
        }
        trap cleanup_mounts EXIT
        mount_target proc nosuid,nodev,noexec proc
        mount_target sysfs ro,nosuid,nodev,noexec sys
        # dracut can use /run for temporary staging while configuring the target.
        run_size=32m
        if [[ $mode == configure ]]; then run_size=192m; fi
        mount_target tmpfs "nosuid,nodev,noexec,mode=755,size=$run_size" run
        # Package hooks use the same private device set as the Arch rootfs builder.
        mount_target tmpfs nosuid,noexec,mode=755,size=8m dev
        while read -r name major minor; do
            mknod -m 666 "$root/dev/$name" c "$major" "$minor"
        done <<'DEVICES'
null 1 3
zero 1 5
full 1 7
random 1 8
urandom 1 9
tty 5 0
DEVICES
        ln -s /proc/self/fd "$root/dev/fd"
        ln -s /proc/self/fd/0 "$root/dev/stdin"
        ln -s /proc/self/fd/1 "$root/dev/stdout"
        ln -s /proc/self/fd/2 "$root/dev/stderr"
        if [[ $mode == install ]]; then
            rm -f -- "$work/packages-installed" "$work/install-pacman.log"
            cache=$root/var/cache/pacman/pkg
            install -d -m 755 -- "$cache" "$work/hooks"
            ln -sf -- /dev/null "$work/hooks/60-reliefos-boot-preflight.hook"
            ln -sf -- /dev/null "$work/hooks/90-reliefos-boot-update.hook"
            db=$root/var/lib/pacman
            install -d -m 755 -- "$db/sync"
            cp -- "$work"/db/sync/*.db "$work"/db/sync/*.db.sig "$db/sync/"
            pacman+=(--root "$root" --dbpath "$db" --cachedir "$cache" --hookdir "$work/hooks")
            retry "${pacman[@]}" --logfile "$work/pacman.log" -Sw "${guest_packages[@]}" || fail 'package download failed'
            # Atomically publish the milestone to the GUI/TTY. Keep pacman's
            # ordinary transaction output visible even when stdout is a pipe.
            : > "$work/packages-downloaded"
            printf '[arch-online] package downloads verified; starting installation\n'
            stdbuf -oL "${pacman[@]}" --logfile "$work/install-pacman.log" \
                -S "${guest_packages[@]}" 2>&1 | tee "$work/transaction.log"
            # Some hooks report errors without changing pacman's exit status.
            if grep -q '^error:' "$work/transaction.log"; then fail 'package transaction reported errors'; fi
            "${pacman[@]}" --logfile "$work/install-pacman.log" -Q "${local_packages[@]}"
            : > "$work/packages-installed"
        else
            locale=$6
            case $locale in en_US.UTF-8|zh_CN.UTF-8|ja_JP.UTF-8) ;; *) fail 'invalid locale' ;; esac
            [[ -f $root/usr/share/zoneinfo/$zone ]] || fail 'unknown time zone'
            ln -sfT -- "../usr/share/zoneinfo/$zone" "$root/etc/localtime"
            sed -i -E 's/^#[[:space:]]*((en_US|zh_CN|ja_JP)\.UTF-8[[:space:]]+UTF-8)[[:space:]]*$/\1/' "$root/etc/locale.gen"
            chroot "$root" /usr/bin/locale-gen
            printf 'LANG=%s\n' "$locale" > "$root/etc/locale.conf"
            install -d -m 755 -- "$root/etc/reliefos"
            systemctl --root="$root" enable reliefos-boot-confirm.service reliefos-pacman-init.service \
                systemd-networkd.service systemd-resolved.service
            if [[ $desktop == console ]]; then
                systemctl --root="$root" set-default multi-user.target
            else
                systemctl --root="$root" enable xdm.service
                systemctl --root="$root" set-default graphical.target
                if [[ $desktop == xfce ]]; then
                    printf 'xfce\n' > "$root/etc/reliefos/desktop-session"
                fi
            fi
            ln -sfT -- ../run/systemd/resolve/stub-resolv.conf "$root/etc/resolv.conf"
            install -m 644 -- "$rpr_config" "$root/etc/pacman.d/reliefos-rpr.conf"
            install -m 644 -- "$work/mirrorlist" "$root/etc/pacman.d/mirrorlist"
            if ! grep -Fxq 'Include = /etc/pacman.d/reliefos-rpr.conf' "$root/etc/pacman.conf"; then
                grep -Eq '^\[core\][[:space:]]*$' "$root/etc/pacman.conf" ||
                    fail 'the target pacman configuration has no core repository'
                sed -i -E '/^\[core\][[:space:]]*$/i Include = /etc/pacman.d/reliefos-rpr.conf\n' \
                    "$root/etc/pacman.conf"
            fi
            : > "$root/etc/machine-id"
            rm -f -- "$root/var/lib/dbus/machine-id"
            release=$(<"$root/usr/lib/reliefos/kernel/current-release")
            [[ $release =~ ^[a-zA-Z0-9][a-zA-Z0-9._+-]*$ ]] || fail 'invalid installed kernel release'
            # The authenticated sync databases are already present. Give the
            # target its own trust database before the bundle's pacman checks.
            target_keyring_started=1
            chroot "$root" /usr/libexec/reliefos/pacman-keyring
            bundle=$(chroot "$root" /usr/bin/reliefos-mkbundle --print-path --persist "/usr/lib/modules/$release" /)
            digest=${bundle##*/}
            [[ ${bundle%/*} == "/.reliefos/kernel-bundles/$release" && $digest =~ ^[a-f0-9]{64}$ ]] ||
                fail 'invalid generated kernel bundle path'
            if [[ -f $work/packages-installed ]]; then
                # shellcheck source=/dev/null
                source /usr/libexec/reliefos/arch-systemd-stamps
                reliefos_mark_systemd_updated "$root" "$work/install-pacman.log" "$work/transaction.log"
            fi
            printf '%s %s\n' "$release" "$digest" > "$work/kernel"
        fi
        trap - EXIT
        cleanup_mounts || fail 'could not clean up target keyring or API filesystems'
        ;;
    *) fail 'unknown installer operation' ;;
esac
