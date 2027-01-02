#!/bin/bash
# Install into the mounted destination from signed packages on the boot medium.
set -euo pipefail
export LC_ALL=C PATH=/usr/bin:/usr/sbin
umask 022

fail() { printf 'installer: %s\n' "$*" >&2; exit 1; }

install_packages() {
    local command total
    read -r total < "$work/package-count"
    [[ $total =~ ^[1-9][0-9]{0,5}$ ]] || fail 'invalid package count'
    # Pacman disables its progress callbacks when stdout is a pipe. A private
    # PTY preserves the official package transaction and its exit status while
    # the collector turns redraws into frontend telemetry and readable logs.
    printf -v command '%q ' stdbuf -oL "${pacman[@]}" --logfile "$work/install-pacman.log" \
        -S "${guest_packages[@]}"
    TERM=dumb SHELL=/bin/bash script --quiet --flush --return \
        --command "stty cols 640 rows 24 && exec $command" /dev/null 2>&1 |
        awk -v total="$total" -f /usr/libexec/reliefos/arch-package-progress.awk |
        tee "$work/transaction.log"
}

# Check the links to the selected archives before passing them to pacman.
check_media_packages() {
    local filename extra size file count=0 bytes=0
    local -a files=() sizes=()
    while IFS=$'\t' read -r filename size extra; do
        [[ $filename == ?*.pkg.tar.* && $filename != *[!a-zA-Z0-9@._+:~-]* &&
           $size =~ ^[1-9][0-9]{0,11}$ && -z $extra ]] || fail 'invalid pacman package plan'
        file=$work/cache/$filename
        [[ -L $file && -L $file.sig && -f $file && -f $file.sig && -s $file.sig ]] ||
            fail "incomplete archive or signature on installation media: $filename"
        files+=("$file")
        sizes+=("$size")
        (( ++count, bytes += size ))
    done < "$work/package-plan"
    (( count > 0 && count <= 999999 && bytes > 0 && bytes <= 1000000000000 )) ||
        fail 'invalid installation package set'
    stat -Lc %s -- "${files[@]}" > "$work/archive-sizes"
    printf '%s\n' "${sizes[@]}" | cmp -s -- - "$work/archive-sizes" ||
        fail 'incorrect package archive size on installation media'
    # Allow for unpacked data, filesystem metadata, and the prepared system.
    printf '%s\n' "$((4 * bytes + 536870912))" > "$work/root-bytes"
    printf '%s\n' "$count" > "$work/package-count"
}

# Locale data are produced by glibc's localedef. The Live system already
# contains the three supported locales for its exact glibc/locale.gen pair.
configure_locales() {
    local live_glibc target_glibc
    if [[ -s /usr/lib/locale/locale-archive ]] &&
        cmp -s -- /etc/locale.gen "$root/etc/locale.gen" &&
        live_glibc=$(/usr/bin/pacman -Q glibc) &&
        target_glibc=$(/usr/bin/pacman --root "$root" -Q glibc) &&
        [[ $live_glibc == "$target_glibc" ]]; then
        install -Dm644 /usr/lib/locale/locale-archive "$root/usr/lib/locale/locale-archive"
    else
        chroot "$root" /usr/bin/locale-gen
    fi
}

# The boot archive belongs to the trusted Live build. Only use it with the
# same kernel ABI and early userspace versions, with native generation as
# the fallback if the target's early userspace requires a different archive.
copy_prepared_initramfs() {
    local release=$1 cache=/usr/lib/reliefos/installer-initramfs runtime
    [[ -s $cache/release && $(<"$cache/release") == "$release" ]] &&
        cmp -s -- "$cache/module.abi" "$root/usr/lib/modules/$release/module.abi" &&
        runtime=$(/usr/bin/pacman --root "$root" -Q glibc systemd systemd-libs dracut kmod reliefos-boot) &&
        [[ -s $cache/runtime && $runtime == "$(<"$cache/runtime")" ]] &&
        (cd -- "$cache" && sha256sum --strict -c --status SHA256SUMS) &&
        install -m644 -- "$cache/initramfs.cpio" "$root/run/reliefos-installer-initramfs.cpio"
}

# GnuPG can leave daemons running after pacman-key exits. Keep their working
# directory and devices in the live system, and install only persistent state.
initialize_target_keyring() (
    local staging=$work/target-keyring installed=$root/etc/pacman.d/gnupg name item
    name=$("$root/usr/libexec/reliefos/rpr-keyring" "$root")
    trap 'gpgconf --homedir "$staging" --kill all' EXIT
    pacman-key --gpgdir "$staging" --init
    pacman-key --gpgdir "$staging" --populate-from "$root/usr/share/pacman/keyrings" \
        --populate archlinux "$name" ladybird
    gpgconf --homedir "$staging" --kill all
    trap - EXIT
    install -d -m 700 -- "$installed"
    for item in gpg.conf gpg-agent.conf common.conf pubring.gpg pubring.kbx public-keys.d trustdb.gpg secring.gpg \
        private-keys-v1.d openpgp-revocs.d; do
        if [[ -e $staging/$item ]]; then
            cp -a -- "$staging/$item" "$installed/"
        fi
    done
    install -Dm644 /dev/null "$root/var/lib/reliefos/pacman-keyring.ready"
)

media_signature_epoch() {
    local signature=$1
    gpg --no-options --batch --list-packets -- "$signature" 2>/dev/null |
        awk '/version 4, created [0-9]+,/ {
            for (i = 1; i <= NF; ++i) {
                if ($i == "created") {
                    timestamp = $(i + 1)
                    sub(/,$/, "", timestamp)
                    print timestamp
                    exit
                }
            }
        }'
}

verify_media_database() {
    local signature=$1 database=$2 timestamp current
    if gpgv --homedir "$work/verify" \
        --keyring /usr/lib/reliefos/installer-rpr.gpg -- "$signature" "$database"; then
        return 0
    fi
    timestamp=$(media_signature_epoch "$signature")
    current=$(date -u +%s)
    if [[ $timestamp =~ ^[0-9]{9,11}$ && $current =~ ^[0-9]{9,11}$ ]] &&
        (( current < timestamp )); then
        fail 'the machine clock is earlier than the signed installation media; set the correct date and time in firmware, then restart the installer'
    fi
    fail 'cannot verify the signed installation package database'
}

(( $# == 7 )) || fail 'expected operation, state directory, desktop, target, locale, time zone and XJ380Layer flag'
mode=$1 work=$2 desktop=$3 root=$4 locale=$5 zone=$6 xj380layer=$7
[[ $EUID == 0 && -d $work && ! -L $work ]] || fail 'invalid installer state directory'
case $desktop in icewm|xfce|console) ;; *) fail 'invalid desktop profile' ;; esac
# The installer package places this shared build input at the guest path.
# shellcheck source=/dev/null
source /usr/libexec/reliefos/arch-guest-packages
declare -a guest_packages local_packages
reliefos_guest_packages "$desktop" "$xj380layer" || fail 'invalid package selection'
package_selection="$desktop $xj380layer"

media=/run/reliefosmedia/install/packages
case $zone in ''|/*|*..*|*[!a-zA-Z0-9_+/-]*) fail 'invalid time zone' ;; esac
pacman=(/usr/bin/pacman --config "$work/pacman.conf" --gpgdir /etc/pacman.d/gnupg
    --cachedir "$work/cache" --noconfirm --color never)

case $mode in
    prepare)
        rm -f -- "$work/packages-verified" "$work/packages-installed"
        if ! mountpoint -q -- /run/reliefosmedia || [[ ! -s $media/packages.lst ]]; then
            fail 'missing offline installation packages'
        fi
        [[ -f /usr/share/zoneinfo/$zone && $(head -c 4 -- "/usr/share/zoneinfo/$zone") == TZif ]] ||
            fail 'unknown time zone'
        case $locale in en_US.UTF-8|zh_CN.UTF-8|ja_JP.UTF-8) ;; *) fail 'invalid locale' ;; esac
        install -d -m 700 -- "$work/verify" "$work/db/sync" "$work/cache"
        for repository in rpr core extra ladybird; do
            cp -- "$media/$repository.db" "$work/db/sync/$repository.db"
            if [[ $repository == rpr || $repository == ladybird || -e $media/$repository.sig ]]; then
                cp -- "$media/$repository.sig" "$work/db/sync/$repository.db.sig"
            fi
        done
        cat > "$work/pacman.conf" <<CONF
[options]
Architecture = x86_64
SigLevel = Required DatabaseOptional TrustedOnly
[rpr]
SigLevel = Required TrustedOnly
Server = file://$work/cache

[core]
Server = file://$work/cache

[extra]
Server = file://$work/cache

[ladybird]
SigLevel = Required TrustedOnly
Server = file://$work/cache
CONF
        pacman+=(--dbpath "$work/db" --logfile "$work/pacman.log")
        # This key is pinned by the live image, independently of the update server.
        verify_media_database "$work/db/sync/rpr.db.sig" "$work/db/sync/rpr.db"
        printf '[installer] resolving dependencies for %s\n' "$desktop"
        "${pacman[@]}" -Sp --print-format $'%f\t%s' "${guest_packages[@]}" > "$work/package-plan"
        # Prebuilt symlinks preserve the original filenames without copying
        # any archive bytes or creating a process for each package.
        cp -a -- /usr/lib/reliefos/installer-package-cache/. "$work/cache/"
        check_media_packages
        printf '[installer] checking %s package archives\n' "$(<"$work/package-count")"
        printf '@reliefos-package 1 %s 0 0\t-\n' "$(<"$work/package-count")"
        # Verify every selected archive with libalpm before formatting a disk.
        "${pacman[@]}" -Sw "${guest_packages[@]}"
        printf '%s\n' "$package_selection" > "$work/packages-verified"
        ;;
    install|configure)
        [[ $root == /* && -d $root && ! -L $root && $root != / ]] || fail 'invalid target'
        mountpoint -q -- "$root" || fail 'target root is not mounted'
        mountpoint -q -- "$root/boot" || fail 'target boot directory is not mounted'
        [[ -s $work/packages-verified && $(<"$work/packages-verified") == "$package_selection" ]] ||
            fail 'package preflight must run first'
        if [[ $mode == configure && ! -f $work/packages-installed ]]; then
            fail 'package installation must run first'
        fi
        mkdir -p -- "$root"/{dev,proc,run,sys,var/lib/pacman}
        mounted=()
        keyring_pid=
        sync=
        cleanup_mounts() {
            local i status=0
            if [[ -n $keyring_pid ]]; then
                wait "$keyring_pid" || status=1
            fi
            if [[ -n $sync ]]; then rm -rf -- "$sync" || status=1; fi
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
            rm -f -- "$work/packages-installed"
            install -d -m 755 -- "$work/hooks"
            ln -sf -- /dev/null "$work/hooks/60-reliefos-boot-preflight.hook"
            ln -sf -- /dev/null "$work/hooks/90-reliefos-boot-update.hook"
            db=$root/var/lib/pacman
            mkdir -- "$db/sync"
            sync=$db/sync
            cp -- "$work"/db/sync/*.db "$work"/db/sync/*.db.sig "$sync/"
            pacman+=(--root "$root" --dbpath "$db" --hookdir "$work/hooks")
            install_packages || fail 'package transaction failed'
            "${pacman[@]}" --logfile "$work/install-pacman.log" -Q "${local_packages[@]}"
        else
            [[ -f $root/usr/share/zoneinfo/$zone ]] || fail 'unknown time zone'
            ln -sfT -- "../usr/share/zoneinfo/$zone" "$root/etc/localtime"
            sed -i -E 's/^#[[:space:]]*((en_US|zh_CN|ja_JP)\.UTF-8[[:space:]]+UTF-8)[[:space:]]*$/\1/' "$root/etc/locale.gen"
            configure_locales
            printf 'LANG=%s\n' "$locale" > "$root/etc/locale.conf"
            chroot "$root" /usr/bin/useradd -D -s /bin/zsh
            install -d -m 755 -- "$root/etc/reliefos"
            systemctl --root="$root" enable reliefos-boot-confirm.service reliefos-pacman-init.service \
                systemd-networkd.service systemd-resolved.service systemd-timesyncd.service
            if [[ $desktop == console ]]; then
                systemctl --root="$root" set-default multi-user.target
            else
                systemctl --root="$root" add-wants graphical.target ly@tty1.service
                systemctl --root="$root" set-default graphical.target
                if [[ $desktop == xfce ]]; then
                    printf 'xfce\n' > "$root/etc/reliefos/desktop-session"
                fi
            fi
            ln -sfT -- ../run/systemd/resolve/stub-resolv.conf "$root/etc/resolv.conf"
            install -m644 -- /etc/pacman.d/reliefos-rpr.conf "$root/etc/pacman.d/reliefos-rpr.conf"
            install -m644 -- "$root/usr/share/reliefos/pacman/mirrorlist" "$root/etc/pacman.d/mirrorlist"
            # Keep filesystem confinement, download-user isolation and seccomp enabled.
            sed -i -E 's/^[[:space:]]*#?[[:space:]]*ParallelDownloads[[:space:]]*=.*/ParallelDownloads = 10/
                /^[[:space:]]*#?[[:space:]]*DisableSandboxFilesystem[[:space:]]*$/d
                /^[[:space:]]*#?[[:space:]]*(Color|ILoveCandy)[[:space:]]*$/d
                /^[[:space:]]*\[options\][[:space:]]*$/a Color\nILoveCandy' \
                "$root/etc/pacman.conf"
            if ! grep -Fxq 'Include = /etc/pacman.d/reliefos-rpr.conf' "$root/etc/pacman.conf"; then
                grep -Eq '^\[core\][[:space:]]*$' "$root/etc/pacman.conf" ||
                    fail 'the target pacman configuration has no core repository'
                sed -i -E '/^\[core\][[:space:]]*$/i Include = /etc/pacman.d/reliefos-rpr.conf\n' \
                    "$root/etc/pacman.conf"
            fi
            if ! grep -Fxq 'Include = /etc/pacman.d/ladybird.conf' "$root/etc/pacman.conf"; then
                printf '\nInclude = /etc/pacman.d/ladybird.conf\n' >> "$root/etc/pacman.conf"
            fi
            : > "$root/etc/machine-id"
            rm -f -- "$root/var/lib/dbus/machine-id"
            release=$(<"$root/usr/lib/reliefos/kernel/current-release")
            [[ $release =~ ^[a-zA-Z0-9][a-zA-Z0-9._+-]*$ ]] || fail 'invalid installed kernel release'
            # The boot bundle queries the already installed package database.
            # The target's independent signing trust can initialize concurrently.
            if chroot "$root" /usr/bin/reliefos-mkinitramfs --supports-local-queries >/dev/null 2>&1; then
                initialize_target_keyring &
                keyring_pid=$!
            else
                initialize_target_keyring
            fi
            prepared=()
            if [[ $desktop == console ]] && copy_prepared_initramfs "$release"; then
                printf '[installer] using the matching installation media initramfs\n'
                prepared=(--from-archive /run/reliefos-installer-initramfs.cpio)
            fi
            bundle=$(chroot "$root" /usr/bin/reliefos-mkbundle --print-path "${prepared[@]}" --persist "/usr/lib/modules/$release" /)
            digest=${bundle##*/}
            [[ ${bundle%/*} == "/.reliefos/kernel-bundles/$release" && $digest =~ ^[a-f0-9]{64}$ ]] ||
                fail 'invalid generated kernel bundle path'
            if [[ -n $keyring_pid ]]; then
                keyring_status=0
                wait "$keyring_pid" || keyring_status=$?
                keyring_pid=
                (( keyring_status == 0 )) || fail 'target keyring initialization failed'
            fi
            # shellcheck source=/dev/null
            source /usr/libexec/reliefos/arch-systemd-stamps
            reliefos_mark_systemd_updated "$root" "$work/install-pacman.log" "$work/transaction.log"
        fi
        trap - EXIT
        cleanup_mounts || fail 'could not clean up target keyring or API filesystems'
        if [[ $mode == install ]]; then
            : > "$work/packages-installed"
        else
            printf '%s %s\n' "$release" "$digest" > "$work/kernel"
        fi
        ;;
    *) fail 'unknown installer operation' ;;
esac
