#!/bin/bash
# Container-side Arch guest assembly. Reserve stdout for the resulting archive.
set -euo pipefail
export LC_ALL=C
exec 3>&1 1>&2
fingerprint=$1
desktop=$2
repository_url=$3
repo=rpr
work=$(mktemp -d /tmp/reliefos-rootfs.XXXXXXXX)
root=$work/root
fail() { printf 'arch-rootfs: %s\n' "$*" >&2; exit 1; }
mkdir -p -- "$root"/{dev,proc,sys,run,var/lib/pacman} "$work/cache"
# The reusable root has no boot filesystem during package installation.
mkdir -- "$work/hooks"
ln -s /dev/null "$work/hooks/90-reliefos-boot-update.hook"

install -m644 -- "/rpr/$repo.gpg" "$work/rpr.gpg"
bash /rpr-trust.sh "$work/rpr.gpg" "$fingerprint" "$work/gnupg"
# The RPR database must be signed by the pinned key, not just any Arch key.
mkdir -m 700 -- "$work/verify"
gpgv --homedir "$work/verify" --keyring "$work/rpr.gpg" -- "/rpr/$repo.db.sig" "/rpr/$repo.db"
pacman-key --gpgdir "$work/gnupg" --populate archlinux
ladybird_fingerprint=$(</guest-keyring/ladybird-fingerprint)
ladybird_primary=$(gpg --no-options --batch --homedir "$work/gnupg" --with-colons \
    --show-keys /guest-keyring/ladybird-key.pub |
    awk -F: '$1 == "pub" {primary = 1} $1 == "fpr" && primary {print $10; primary = 0}')
[[ $ladybird_fingerprint =~ ^[0-9A-F]{40}$ && $ladybird_primary == "$ladybird_fingerprint" ]] ||
    fail 'Ladybird public key does not match the pinned fingerprint'
pacman-key --gpgdir "$work/gnupg" --add /guest-keyring/ladybird-key.pub
pacman-key --gpgdir "$work/gnupg" --lsign-key "$ladybird_fingerprint"
cat > "$work/pacman.conf" <<'CONF'
[options]
Architecture = x86_64
SigLevel = Required DatabaseOptional TrustedOnly
LocalFileSigLevel = Required TrustedOnly
ParallelDownloads = 10

[rpr]
SigLevel = Required TrustedOnly
Server = file:///rpr

[core]
Include = /etc/pacman.d/mirrorlist

[extra]
Include = /etc/pacman.d/mirrorlist
CONF
cat /guest-keyring/ladybird.conf >> "$work/pacman.conf"

# Give install scripts and hooks Linux API filesystems without exposing the
# host's /dev, init sockets or writable /sys. Container teardown owns cleanup
# if the transaction aborts before the explicit unmounts below.
mount -t proc -o nosuid,nodev,noexec proc "$root/proc"
mount -t sysfs -o ro,nosuid,nodev,noexec sysfs "$root/sys"
mount -t tmpfs -o nosuid,nodev,noexec,mode=755,size=32m tmpfs "$root/run"
mount -t tmpfs -o nosuid,noexec,mode=755,size=8m tmpfs "$root/dev"
mknod -m 666 "$root/dev/null" c 1 3
mknod -m 666 "$root/dev/zero" c 1 5
mknod -m 666 "$root/dev/full" c 1 7
mknod -m 666 "$root/dev/random" c 1 8
mknod -m 666 "$root/dev/urandom" c 1 9
mknod -m 666 "$root/dev/tty" c 5 0
ln -s /proc/self/fd "$root/dev/fd"
ln -s /proc/self/fd/0 "$root/dev/stdin"
ln -s /proc/self/fd/1 "$root/dev/stdout"
ln -s /proc/self/fd/2 "$root/dev/stderr"

pacman=(pacman --config "$work/pacman.conf" --root "$root" --cachedir "$work/cache"
    --gpgdir "$work/gnupg" --logfile "$work/pacman.log" --hookdir "$work/hooks" --noconfirm)
# The host entry bind-mounts this shared build input.
# shellcheck source=/dev/null
source /guest-packages.sh
declare -a guest_packages local_packages
reliefos_guest_packages "$desktop" || fail "invalid desktop profile: $desktop"
if [[ $desktop == installer ]]; then
    # Resolve every target with and without XJ380Layer against the live
    # system's databases, before installing anything in the resolver's root.
    "${pacman[@]}" -Sy
    media=$root/install/packages
    cache=$root/usr/lib/reliefos/installer-package-cache
    mkdir -p -- "$media" "$cache"
    # The media snapshot and the target's update server can use different keys.
    install -Dm644 -- "$work/rpr.gpg" "$root/install/trust/rpr.gpg"
    printf '%s\n' "$fingerprint" > "$root/install/trust/fingerprint"
    for repository in rpr core extra ladybird; do
        index=$root/var/lib/pacman/sync/$repository.db
        install -m644 -- "$index" "$media/$repository.db"
        if [[ $repository == rpr || $repository == ladybird || -s $index.sig ]]; then
            install -m644 -- "$index.sig" "$media/$repository.sig"
        fi
    done
    for target in icewm xfce console; do
        for xj380layer in 0 1; do
            reliefos_guest_packages "$target" "$xj380layer"
            if ! "${pacman[@]}" -Sp --print-format '%f' "${guest_packages[@]}" > "$work/media-resolve"; then
                cat "$work/media-resolve" >&2
                fail "could not resolve installer packages for $target (XJ380Layer=$xj380layer)"
            fi
            cat "$work/media-resolve" >> "$work/media-packages"
            "${pacman[@]}" -Sw "${guest_packages[@]}"
        done
    done
    sort -u -- "$work/media-packages" > "$work/media-packages.sorted"
    # Use portable ISO9660 identifiers and small directories so readers can
    # locate each archive without repeatedly scanning a large optical extent.
    number=0
    while IFS= read -r filename; do
        [[ $filename == ?*.pkg.tar.* && $filename != *[!a-zA-Z0-9@._+:~-]* ]] ||
            fail "invalid package filename: $filename"
        printf -v group 'd%04d/d%02d' "$((number / 64))" "$((number / 8 % 8))"
        printf -v id '%s/p%06d' "$group" "$((++number))"
        mkdir -p -- "$media/$group"
        ln -- "$work/cache/$filename" "$media/$id.pkg"
        ln -- "$work/cache/$filename.sig" "$media/$id.sig"
        ln -s -- "/run/reliefosmedia/install/packages/$id.pkg" "$cache/$filename"
        ln -s -- "/run/reliefosmedia/install/packages/$id.sig" "$cache/$filename.sig"
        printf '%s %s\n' "$id" "$filename"
    done < "$work/media-packages.sorted" > "$media/packages.lst"
    [[ -s $media/packages.lst ]] || fail 'empty installation package set'
    reliefos_guest_packages "$desktop"
    "${pacman[@]}" -S "${guest_packages[@]}" 2>&1 | tee "$work/transaction.log"
else
    "${pacman[@]}" -Syu "${guest_packages[@]}" 2>&1 | tee "$work/transaction.log"
fi
# libalpm can report a failing post-transaction hook but still return success.
if grep -q '^error:' "$work/transaction.log"; then fail 'pacman reported an install script or hook error'; fi

"${pacman[@]}" -Q filesystem glibc pacman systemd systemd-sysvcompat dbus-broker dbus-broker-units \
    linux-firmware-intel iw wpa_supplicant iwd bash zsh dracut ntfs-3g "${local_packages[@]}"
chroot "$root" /usr/bin/usermod -s /bin/zsh root
chroot "$root" /usr/bin/useradd -D -s /bin/zsh
test -x "$root/usr/bin/lowntfs-3g"
test -x "$root/usr/bin/reliefos-ntfs"
for file in usr/bin/iw usr/bin/wpa_supplicant usr/bin/wpa_cli usr/bin/iwctl usr/lib/iwd/iwd; do
    [[ -x $root/$file ]] || fail "missing wireless executable: $file"
done
for file in usr/lib/systemd/system/iwd.service usr/share/dbus-1/system-services/net.connman.iwd.service; do
    [[ -s $root/$file ]] || fail "missing iwd service integration: $file"
done
firmware=$root/usr/lib/firmware/iwlwifi-9000-pu-b0-jf-b0-46.ucode
[[ -s $firmware || -s $firmware.zst ]] || fail 'missing Intel AC 9462 API-46 firmware'
for entry in bin:usr/bin sbin:usr/bin lib:usr/lib lib64:usr/lib usr/sbin:bin; do
    [[ $(readlink -- "$root/${entry%:*}") == "${entry#*:}" ]] || fail "unexpected merged-usr link: ${entry%:*}"
done
[[ $(readlink -- "$root/etc/os-release") == ../usr/lib/reliefos/os-release ]]
grep -Fxq ID=reliefos "$root/etc/os-release"
grep -Fxq DEFAULT_HOSTNAME=reliefos "$root/etc/os-release"
[[ $(readlink -- "$root/sbin/init") == ../lib/systemd/systemd ]]
for file in usr/lib/systemd/systemd-{journald,udevd,logind,networkd,resolved,timesyncd} \
    usr/bin/reliefdriver usr/bin/sudo usr/libexec/reliefos/reliefdriver-askpass \
    usr/bin/dbus-broker-launch usr/bin/dracut usr/bin/paru usr/bin/reliefos-mkinitramfs usr/bin/reliefos-mkbundle \
    usr/bin/reliefos-kernel-bundle usr/bin/reliefos-kernel-prune \
    usr/bin/reliefos-boot-preflight usr/bin/reliefos-boot-update usr/libexec/reliefos/kernel-bundle \
    usr/libexec/reliefos/pacman-keyring; do
    [[ -x $root/$file ]] || fail "missing executable: $file"
done
for file in usr/lib/libreliefos.so.2 usr/lib/dracut/dracut-functions.sh usr/lib/systemd/system/dbus.service \
    usr/share/libalpm/hooks/90-reliefos-boot-update.hook \
    usr/lib/systemd/system/reliefos-boot-confirm.service \
    usr/lib/systemd/system/reliefos-pacman-init.service \
    usr/share/libalpm/hooks/reliefos-keyring-update.hook usr/lib/udev/hwdb.bin \
    var/lib/systemd/catalog/database etc/pam.d/system-login; do
    [[ -s $root/$file ]] || fail "missing installed or generated file: $file"
done
chroot "$root" /usr/bin/getconf GNU_LIBC_VERSION
chroot "$root" /sbin/init --version
# locale-gen builds the glibc archive from the system locale definitions.
sed -i -E 's/^#[[:space:]]*((en_US|zh_CN|ja_JP)\.UTF-8[[:space:]]+UTF-8)[[:space:]]*$/\1/' "$root/etc/locale.gen"
chroot "$root" /usr/bin/locale-gen
locales=$(chroot "$root" /usr/bin/locale -a)
for locale in en_US.utf8 zh_CN.utf8 ja_JP.utf8; do
    grep -Fxq "$locale" <<< "$locales" || fail "missing generated locale: $locale"
done
printf 'LANG=en_US.UTF-8\n' > "$root/etc/locale.conf"
if [[ $desktop == installer ]]; then
    "${pacman[@]}" -Q bash coreutils pacman less busybox strace squashfuse pv plymouth reliefos-fileman reliefos-taskmgr reliefos-reliefshare reliefos-reliefdriver ladybird shared-mime-info
    "${pacman[@]}" -Q reliefos-reliefrescue
    for file in usr/bin/reliefrescue usr/bin/e2fsck usr/bin/fsck.fat usr/bin/chpasswd usr/bin/pkexec \
        usr/bin/installer usr/bin/icewm-session usr/bin/icewm usr/bin/Xorg usr/bin/xinit usr/bin/xauth \
        usr/bin/squashfuse_ll usr/bin/st usr/bin/bash usr/bin/zsh usr/bin/ls usr/bin/pacman usr/bin/less usr/bin/busybox usr/bin/strace \
        usr/bin/network-controller usr/libexec/reliefos/network-configuration \
        usr/bin/reliefdriver usr/bin/sudo usr/libexec/reliefos/reliefdriver-askpass \
        usr/bin/taskmgr usr/bin/reliefshare usr/bin/dbus-run-session usr/bin/fileman usr/libexec/reliefos/fileman-volume-helper \
        opt/ladybird/bin/ladybird \
        usr/libexec/reliefos/arch-offline-install usr/bin/mkfs.ext4 usr/bin/mkfs.fat; do
        [[ -x $root/$file ]] || fail "missing installer executable: $file"
    done
    [[ $(readlink -- "$root/usr/bin/ladybird") == /opt/ladybird/bin/ladybird ]] ||
        fail 'unexpected installer Ladybird executable link'
    for file in usr/share/applications/taskmgr.desktop usr/share/applications/reliefshare.desktop usr/share/applications/fileman.desktop usr/share/applications/reliefdriver.desktop usr/share/applications/org.ladybird.Ladybird.desktop \
        usr/share/applications/reliefrescue.desktop usr/share/polkit-1/actions/org.reliefos.rescue.policy \
        usr/share/mime/mime.cache; do
        [[ -s $root/$file ]] || fail "missing installer desktop integration: $file"
    done
    [[ -s $root/usr/libexec/reliefos/arch-systemd-stamps ]] ||
        fail 'missing installer systemd stamp helper'
    systemctl --root="$root" set-default multi-user.target
elif [[ $desktop == console ]]; then
    systemctl --root="$root" set-default multi-user.target
else
    "${pacman[@]}" -Q cups cups-filters ghostscript avahi ladybird plymouth
    for file in usr/bin/Xorg usr/bin/xdm usr/bin/icewm-session usr/bin/st usr/bin/dex \
        usr/bin/calc usr/bin/fileman usr/bin/reliefshare usr/bin/osver usr/bin/reliefdriver usr/bin/lpadmin usr/bin/lpinfo usr/bin/gs \
        usr/lib/cups/backend/reliefnt-usblp opt/ladybird/bin/ladybird; do
        [[ -x $root/$file ]] || fail "missing desktop executable: $file"
    done
    [[ $(readlink -- "$root/usr/bin/ladybird") == /opt/ladybird/bin/ladybird ]] ||
        fail 'unexpected Ladybird executable link'
    [[ -s $root/usr/share/applications/org.ladybird.Ladybird.desktop && -s $root/etc/xdg/mimeapps.list ]] ||
        fail 'missing default browser desktop integration'
    for unit in cups.socket avahi-daemon.service; do
        [[ -s $root/usr/lib/systemd/system/$unit ]] || fail "missing printing service unit: $unit"
    done
    if [[ $desktop == xfce ]]; then
        [[ -x $root/usr/bin/startxfce4 ]] || fail 'missing Xfce session launcher'
        printf 'xfce\n' > "$root/etc/reliefos/desktop-session"
    fi
    [[ $("${pacman[@]}" -Qoq -- "$root/etc/pam.d/xdm") == xorg-xdm ]] ||
        fail 'XDM PAM configuration has an unexpected owner'
    [[ $("${pacman[@]}" -Qoq -- "$root/etc/reliefos/xdm/xdm-config") == reliefos-desktop ]] ||
        fail 'ReliefOS XDM configuration has an unexpected owner'
    systemctl --root="$root" enable xdm.service
    [[ $(readlink -- "$root/etc/systemd/system/display-manager.service") == /usr/lib/systemd/system/xdm.service ]] ||
        fail 'XDM display manager alias is missing'
    systemctl --root="$root" enable cups.socket avahi-daemon.service
    for service in cups.socket avahi-daemon.service; do
        [[ $(systemctl --root="$root" is-enabled "$service") == enabled ]] ||
            fail "printing service is not enabled: $service"
    done
    systemctl --root="$root" set-default graphical.target
fi
systemctl --root="$root" enable reliefos-pacman-init.service \
    systemd-networkd.service systemd-resolved.service systemd-timesyncd.service
for service in systemd-networkd.service systemd-resolved.service systemd-timesyncd.service; do
    [[ $(systemctl --root="$root" is-enabled "$service") == enabled ]] ||
        fail "network service is not enabled: $service"
done
if [[ $desktop != installer ]]; then
    systemctl --root="$root" enable reliefos-boot-confirm.service
fi
# The new guest uses resolved's local stub. Arch filesystem retains ownership.
ln -sfT -- ../run/systemd/resolve/stub-resolv.conf "$root/etc/resolv.conf"
[[ $(readlink -- "$root/etc/resolv.conf") == ../run/systemd/resolve/stub-resolv.conf ]]
[[ $("${pacman[@]}" -Qoq -- "$root/etc/resolv.conf") == filesystem ]] ||
    fail 'resolver configuration has an unexpected owner'
[[ $("${pacman[@]}" -Qoq -- "$root/usr/lib/systemd/network/89-reliefos-wired.network") == reliefos-filesystem ]] ||
    fail 'wired network configuration has an unexpected owner'
if [[ $desktop != installer ]]; then
    [[ $(systemctl --root="$root" is-enabled reliefos-boot-confirm.service) == enabled ]] ||
        fail 'boot confirmation service is not enabled'
fi
[[ $(systemctl --root="$root" is-enabled reliefos-pacman-init.service) == enabled ]] ||
    fail 'pacman keyring initialization service is not enabled'
shopt -s nullglob
releases=("$root"/usr/lib/modules/*)
[[ ${#releases[@]} == 1 && -d ${releases[0]} ]] || fail 'expected one installed kernel release'
release=${releases[0]##*/}
[[ $(<"$root/usr/lib/reliefos/kernel/current-release") == "$release" ]] || fail 'installed kernel release does not match the update package'
[[ $("${pacman[@]}" -Qoq -- "$root/usr/lib/reliefos/kernel/current-release") == reliefos-kernel ]] || fail 'installed kernel release has an unexpected owner'
# The live root already has Plymouth. Its reusable dracut archive is for
# console targets, which do not install the desktop package or its theme.
if [[ $desktop == installer ]]; then
    install -d "$root/etc/dracut.conf.d"
    printf 'omit_dracutmodules+=" plymouth "\n' > "$root/etc/dracut.conf.d/99-reliefos-installer-cache.conf"
fi
chroot "$root" /usr/bin/reliefos-mkbundle --persist "/usr/lib/modules/$release" /
if [[ $desktop == installer ]]; then
    rm -- "$root/etc/dracut.conf.d/99-reliefos-installer-cache.conf"
fi
bundles=("$root/.reliefos/kernel-bundles/$release/"*)
[[ ${#bundles[@]} == 1 && -d ${bundles[0]} && ! -L ${bundles[0]} ]] || fail 'expected one persistent kernel bundle'
digest=${bundles[0]##*/}
[[ $digest =~ ^[0-9a-f]{64}$ ]] || fail 'invalid persistent kernel bundle digest'
chroot "$root" /usr/bin/reliefos-kernel-bundle --inspect "/.reliefos/kernel-bundles/$release/$digest" "$release"
rm -f -- "$root/.reliefos/kernel-bundles/$release/.publish.lock"

# The guest selects its own online repository and initializes a separate
# pacman trust store on first boot from the installed public keyrings.
printf '[rpr]\nSigLevel = Required TrustedOnly\nServer = %s\n' "$repository_url" > "$root/etc/pacman.d/reliefos-rpr.conf"
install -m644 /guest-mirrorlist "$root/etc/pacman.d/mirrorlist"
[[ $(grep -Ec '^\[core\][[:space:]]*$' "$root/etc/pacman.conf") == 1 ]] || fail 'cannot locate the Arch core repository in pacman.conf'
# Enable pacman's filesystem confinement together with its download user and seccomp.
awk '/^[[:space:]]*#?[[:space:]]*DisableSandboxFilesystem[[:space:]]*$/ { next }
     /^[[:space:]]*#?[[:space:]]*ParallelDownloads[[:space:]]*=/ { $0 = "ParallelDownloads = 10" }
     /^\[core\][[:space:]]*$/ { print "Include = /etc/pacman.d/reliefos-rpr.conf" }
     { print }' \
    "$root/etc/pacman.conf" > "$root/etc/pacman.conf.new"
printf '\nInclude = /etc/pacman.d/ladybird.conf\n' >> "$root/etc/pacman.conf.new"
chmod --reference="$root/etc/pacman.conf" "$root/etc/pacman.conf.new"
mv -f -- "$root/etc/pacman.conf.new" "$root/etc/pacman.conf"
sed -i -E '/^[[:space:]]*#?[[:space:]]*(Color|ILoveCandy)[[:space:]]*$/d
    /^[[:space:]]*\[options\][[:space:]]*$/a Color\nILoveCandy' "$root/etc/pacman.conf"
: > "$root/etc/machine-id"
rm -f -- "$root/var/lib/dbus/machine-id"
rm -rf -- "$root/var/lib/pacman/sync"
grep -qv '^#' "$root/etc/pacman.conf"
if grep -Eq '^[[:space:]]*(NoExtract|Server[[:space:]]*=[[:space:]]*file:)' "$root/etc/pacman.conf"; then
    fail 'build-only pacman configuration leaked into the guest'
fi
[[ ! -e $root/etc/pacman.d/gnupg ]]
# shellcheck source=/dev/null
source /systemd-stamps.sh
reliefos_mark_systemd_updated "$root" "$work/pacman.log" "$work/transaction.log"
# Generate the installer initrd here, while dracut has procfs, sysfs and
# /dev/fd. The image assembler only compresses this completed archive.
if [[ $desktop == installer ]]; then
    install -d "$root/etc/reliefos"
    {
        printf '%s\n' "$RELIEFOS_LIVE_REVISION" "$SOURCE_DATE_EPOCH" "$release"
        pacman --root "$root" -Q
    } | sha256sum | cut -d ' ' -f1 > "$root/etc/reliefos/live-image"
    install -Dm755 /source/system/installer/installer-session "$root/usr/libexec/reliefos/installer-session"
    install -Dm755 /ventoy-media "$root/usr/libexec/reliefos/ventoy-media"
    sh /source/tools/build/install-plymouth-theme.sh /source "$root"
    chroot "$root" /usr/bin/plymouth-set-default-theme reliefos
    bash /source/tools/build/arch-live-initramfs.sh /source "$root" "$root/install/early.cpio"
fi
umount "$root/dev" "$root/run" "$root/sys" "$root/proc"
tar --sort=name --numeric-owner --acls --xattrs --xattrs-include='*' --one-file-system \
    --zstd -C "$root" -cf - . >&3
