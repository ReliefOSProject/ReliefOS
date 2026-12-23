#!/bin/bash
# Build a small boot loader tree and one complete read-only live root image.
# GRUB loads the SquashFS as a Multiboot module, so the kernel can mount the
# whole userspace directly from reserved memory without expanding it into an
# initramfs archive during the firmware boot handoff.
set -euo pipefail
source_root=$1 output=$2 uid=$3 gid=$4
export LC_ALL=C TZ=UTC
epoch=${SOURCE_DATE_EPOCH:?missing reproducible build epoch}
artifacts=$output/images
[[ ! -L $artifacts ]]
mkdir -p -- "$artifacts"
chown -- "$uid:$gid" "$artifacts"
work=$(mktemp -d "$artifacts/.arch-installer.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
root=$work/root
mkdir -- "$root"
tar --zstd --numeric-owner --same-owner --same-permissions \
    -xf /rootfs.tar.zst -C "$root"

release=$(< "$root/usr/lib/reliefos/kernel/current-release")
[[ $release =~ ^[a-zA-Z0-9][a-zA-Z0-9._+-]*$ ]]
shopt -s nullglob
bundles=("$root/.reliefos/kernel-bundles/$release/"*)
[[ ${#bundles[@]} == 1 && -d ${bundles[0]} && ! -L ${bundles[0]} ]]
bundle=${bundles[0]}
version=usr/lib/reliefos/kernel/$release
(cd -- "$bundle" && sha256sum --strict -c "$version/SHA256SUMS")

export RELIEFOS_KERNEL_TOOLS=$output/host/bin/reliefos-kernel-tools
export RELIEFOS_BOOT_ENV=$bundle/$version/boot.env
export GRUB_MKSTANDALONE=$output/grub-efi/bin/grub-mkstandalone
efi=$output/grub-efi/lib/grub/x86_64-efi
bios=$output/grub-host/lib/grub/i386-pc
sh "$source_root/tools/build/boot-stage.sh" "$source_root" "$efi" "$bios" \
    "$bundle/$version/kernel.sys" "$bundle/$version/initramfs.cpio" /usr/share/grub/unicode.pf2 \
    "$root/install/esp" "$epoch"
# The live boot needs its own kernel and userspace. Only reusable loader
# resources belong in the installer's target boot source.
mkdir -p -- "$work/tree/"{reliefos,grub/fonts,EFI/BOOT}
mkdir -- "$work/tree/install"
mv -- "$root/install/packages" "$work/tree/install/"
install -m644 -- "$bundle/$version/kernel.sys" "$work/tree/reliefos/kernel.sys"
install -m644 -- "$root/install/esp/grub/fonts/unicode.pf2" "$work/tree/grub/fonts/"
printf 'ReliefOS offline installer v1\n' > "$work/tree/reliefos.id"
# The checked generic dracut archive can boot a console target with the
# same kernel and early userspace. Move it before removing bundle staging.
cache=$root/usr/lib/reliefos/installer-initramfs
mkdir -p -- "$cache"
mv -- "$bundle/$version/initramfs.cpio" "$cache/initramfs.cpio"
install -m644 "$bundle/usr/lib/modules/$release/module.abi" "$cache/module.abi"
printf '%s\n' "$release" > "$cache/release"
pacman --root "$root" -Q glibc systemd systemd-libs dracut kmod reliefos-boot > "$cache/runtime"
(cd -- "$cache" && sha256sum -- initramfs.cpio > SHA256SUMS)
rm -rf -- "$root/.reliefos/kernel-bundles" "$root/install/esp/reliefos/"{versions,state}
# Seal the snapshot's pinned trust into the live image. The target selects
# its own keyring from its update configuration after installing packages.
trust=$root/install/trust
fingerprint=$(<"$trust/fingerprint")
verification=$work/gnupg
bash "$source_root/tools/build/arch-rpr-trust.sh" "$trust/rpr.gpg" "$fingerprint" "$verification"
install -Dm644 -- "$trust/rpr.gpg" "$root/usr/lib/reliefos/installer-rpr.gpg"
rm -- "$trust/rpr.gpg" "$trust/fingerprint"
rmdir -- "$trust"
pacman-key --gpgdir "$verification" --populate-from "$root/usr/share/pacman/keyrings" \
    --populate archlinux ladybird
gpgconf --homedir "$verification" --kill gpg-agent
install -d -m 700 "$root/etc/pacman.d/gnupg"
for item in gpg.conf pubring.gpg pubring.kbx trustdb.gpg; do
    if [[ -f $verification/$item ]]; then
        install -m 600 "$verification/$item" "$root/etc/pacman.d/gnupg/$item"
    fi
done
# The live keyring verifies against the public keys shipped on the medium.
printf '%s\n' no-auto-key-retrieve disable-dirmngr >> "$root/etc/pacman.d/gnupg/gpg.conf"
install -Dm644 /dev/null "$root/var/lib/reliefos/pacman-keyring.ready"
install -Dm644 "$source_root/system/xorg/xorg.conf" "$root/etc/X11/xorg.conf"
install -Dm755 "$source_root/system/xorg/xorg-tty-wrapper" "$root/usr/lib/reliefos/xorg-tty-wrapper"
sh "$source_root/tools/build/install-plymouth-theme.sh" "$source_root" "$root"
install -Dm755 "$source_root/system/installer/installer-session" "$root/usr/libexec/reliefos/installer-session"
install -Dm755 "$output/host/bin/reliefos-ventoy-media" "$root/usr/libexec/reliefos/ventoy-media"
install -Dm644 -t "$root/etc/reliefos/installer/icewm" "$source_root/system/installer/icewm/"{preferences,theme,toolbar,menu}
install -Dm644 "$source_root/packages/arch/reliefos-desktop/mimeapps.list" "$root/etc/xdg/mimeapps.list"
install -Dm644 "$source_root/system/installer/reliefos-installer.service" "$root/usr/lib/systemd/system/reliefos-installer.service"
# The diagnostic boot entry uses systemd's root shell on ReliefNT's tty2.
test -x "$root/usr/lib/systemd/system-generators/systemd-debug-generator"
test -r "$root/usr/lib/systemd/system/debug-shell.service"
test -x "$root/bin/bash"
install -d "$root/etc/systemd/system/debug-shell.service.d"
cat > "$root/etc/systemd/system/debug-shell.service.d/terminal.conf" <<'EOF'
[Service]
Environment=TERM=xterm
EOF
# systemd can select a console getty in addition to the VT-specific one.
# The installer session is the sole owner of the live console.
systemctl --root="$root" mask getty@tty1.service console-getty.service \
    archlinux-keyring-wkd-sync.timer archlinux-keyring-wkd-sync.service dirmngr@.socket
systemctl --root="$root" enable reliefos-installer.service
for tool in grub-install grub-bios-setup grub-probe grub-mkimage; do
    install -Dm755 "$output/grub-host/bin/$tool" "$root/usr/bin/$tool"
done
# Seal the complete live userspace as one read-only image. The image includes
# the desktop, installer, browser and all runtime libraries, while the ISO
# itself contains only this compressed root plus the kernel and GRUB files.
root_image=$work/root.squashfs
find "$root" -exec touch -h -d "@$epoch" {} +
mksquashfs "$root" "$root_image" \
    -noappend -comp zstd -b 131072 -no-fragments -no-exports \
    -no-progress -processors 1
[[ -s $root_image ]]
rm -rf -- "$root"

sh "$source_root/tools/build/iso.sh" "$source_root" "$efi" "$work/tree" \
    "$root_image" "$source_root/boot/grub/arch-installer.cfg" \
    "$artifacts/reliefos-installer.iso" "$epoch" "$bios" "$output/grub-host/bin/grub-mkimage"
chown -- "$uid:$gid" "$artifacts/reliefos-installer.iso" "$artifacts/reliefos-installer.xorriso.log"
