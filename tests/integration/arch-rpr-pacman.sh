#!/bin/bash
# Run only in the disposable Arch container. No host pacman state is visible.
set -euo pipefail
export LC_ALL=C
fingerprint=$1
repo=rpr
keyring=reliefos
work=$(mktemp -d /tmp/reliefos-rpr-client.XXXXXXXX)
served=$work/served
mkdir -p "$served" "$work/root" "$work/db" "$work/cache" "$work/hooks"
# This fixture checks archives and ownership with a package database in an
# otherwise empty installation root.
ln -s /dev/null "$work/hooks/90-reliefos-boot-update.hook"
ln -s /dev/null "$work/hooks/reliefos-keyring-update.hook"
# Only the preinstalled Arch dependency metadata is needed in this test root.
cp -a /var/lib/pacman/local "$work/db/"
cp -- /rpr/* "$served/"
(cd -- "$served" && sha256sum --quiet -c SHA256SUMS)
shopt -s nullglob
paru=("$served"/paru-*-x86_64.pkg.tar.zst)
if (( ${#paru[@]} != 1 )); then
    echo 'testing RPR: expected one signed paru archive' >&2
    exit 1
fi
test -s "${paru[0]}.sig"
python3 - "$served" "$work/port" <<'PY' &
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import sys

handler = partial(SimpleHTTPRequestHandler, directory=sys.argv[1])
with ThreadingHTTPServer(("127.0.0.1", 0), handler) as server:
    Path(sys.argv[2]).write_text(str(server.server_port))
    server.serve_forever()
PY
server=$!
trap 'kill "$server" 2>/dev/null || :; wait "$server" 2>/dev/null || :' EXIT
for ((attempt=0; attempt<100; attempt++)); do
    [[ -s $work/port ]] && break
    kill -0 "$server"
    sleep 0.05
done
port=$(<"$work/port")
[[ $port =~ ^[0-9]+$ ]]
cat > "$work/pacman.conf" <<CONF
[options]
Architecture = x86_64
SigLevel = Required TrustedOnly
LocalFileSigLevel = Required TrustedOnly

[$repo]
Server = http://127.0.0.1:$port
SigLevel = Required TrustedOnly
CONF
pacman=(pacman --config "$work/pacman.conf" --root "$work/root" --dbpath "$work/db"
    --cachedir "$work/cache" --gpgdir "$work/gnupg" --logfile "$work/pacman.log" \
    --hookdir "$work/hooks" --noconfirm)
assumed_dependencies=(--assume-installed cpio --assume-installed cups --assume-installed cups-filters
    --assume-installed dracut --assume-installed ghostscript --assume-installed noto-fonts-cjk
    --assume-installed polkit --assume-installed polkit-gnome --assume-installed shared-mime-info
    --assume-installed zsh)

wrong=0${fingerprint:1}
[[ $wrong != "$fingerprint" ]] || wrong=1${fingerprint:1}
if bash /rpr-trust.sh /rpr/$repo.gpg "$wrong" "$work/wrong" > "$work/wrong.log" 2>&1; then
    echo 'trust bootstrap accepted a different fingerprint' >&2; exit 1
fi
grep -Fq 'public key does not match the pinned fingerprint' "$work/wrong.log"
[[ ! -e $work/wrong ]]
bash /rpr-trust.sh /rpr/$repo.gpg "$fingerprint" "$work/gnupg"

# A valid-looking database with a mismatched detached signature cannot sync.
printf 'modified\n' >> "$served/$repo.db"
if "${pacman[@]}" -Syy > "$work/bad-db.log" 2>&1; then
    echo 'pacman accepted a modified signed database' >&2; exit 1
fi
grep -Eqi 'invalid.*signature|signature.*(invalid|wrong)' "$work/bad-db.log" || {
    cat "$work/bad-db.log" >&2; exit 1;
}
cp -- "/rpr/$repo.db" "$served/$repo.db"

# Keep package bytes and checksums intact; give pacman the wrong signature.
archives=("$served"/libreliefos-*.pkg.tar.zst)
[[ ${#archives[@]} == 1 ]]
cp -- "/rpr/$repo.db.sig" "${archives[0]}.sig"
if "${pacman[@]}" -Syy "${assumed_dependencies[@]}" --noscriptlet libreliefos "$keyring-keyring" > "$work/bad-package.log" 2>&1; then
    echo 'pacman accepted a package with a different signature' >&2; exit 1
fi
grep -Eqi 'invalid.*signature|signature.*(invalid|wrong)' "$work/bad-package.log" || {
    cat "$work/bad-package.log" >&2; exit 1;
}
[[ ! -e $work/root/usr/lib/libreliefos.so.2 ]]
cp -- "/rpr/${archives[0]##*/}.sig" "${archives[0]}.sig"
# Use a fresh cache so a rejected signature cannot survive the retry.
mkdir "$work/cache-good"
"${pacman[@]}" -U "${assumed_dependencies[@]}" --noscriptlet /previous/paru-0.0.0-1-x86_64.pkg.tar.gz \
    /previous/reliefos-kernel-previous.pkg.tar.gz /previous/reliefos-kernel-old.pkg.tar.gz \
    /previous/libreliefos-5.3.4-1-x86_64.pkg.tar.gz /previous/reliefos-boot-0-1-any.pkg.tar.gz
[[ $("${pacman[@]}" -Q paru) == 'paru 0.0.0-1' ]]
printf '# locally customized\n' > "$work/root/etc/paru.conf"
"${pacman[@]}" --cachedir "$work/cache-good" -Syyu "${assumed_dependencies[@]}" --noscriptlet libreliefos reliefos-filesystem \
    reliefos-kernel reliefos-boot reliefos-calc reliefos-fileman reliefos-osver reliefos-installer \
    reliefos-packages reliefos-imageview reliefos-minesweeper reliefos-paint reliefos-relieftodo \
    reliefos-reliefcapture reliefos-reliefclipboard reliefos-reliefexcel reliefos-reliefppt \
    reliefos-reliefword "$keyring-keyring"
"${pacman[@]}" -Q libreliefos "$keyring-keyring" paru reliefos-filesystem reliefos-boot
# Check ownership and branding against the installation root, not the container.
"${pacman[@]}" -Qo -- "$work/root/etc/os-release" "$work/root/usr/lib/reliefos/os-release" > "$work/os-release.owners"
[[ $(grep -Fc ' is owned by reliefos-filesystem ' "$work/os-release.owners") == 2 ]]
[[ $(readlink "$work/root/etc/os-release") == ../usr/lib/reliefos/os-release ]]
grep -Fxq 'ID=reliefos' "$work/root/etc/os-release"
grep -Fxq 'ID_LIKE=arch' "$work/root/etc/os-release"
version=$("${pacman[@]}" -Q libreliefos)
version=${version#libreliefos }
grep -Fxq "VERSION_ID=${version%-*}" "$work/root/etc/os-release"
# The identity package must not claim Arch's vendor file or merged-usr links.
"${pacman[@]}" -Qlq reliefos-filesystem > "$work/filesystem.files"
network=usr/lib/systemd/network/89-reliefos-wired.network
[[ $("${pacman[@]}" -Qoq -- "$work/root/$network") == reliefos-filesystem ]]
for setting in '[Match]' 'Kind=!*' 'Type=ether' '[Network]' 'DHCP=yes' 'IPv6AcceptRA=yes'; do
    grep -Fxq "$setting" "$work/root/$network"
done
filesystem_archives=("$served"/reliefos-filesystem-*-any.pkg.tar.zst)
[[ ${#filesystem_archives[@]} == 1 ]]
bsdtar -xOf "${filesystem_archives[0]}" .PKGINFO > "$work/filesystem.metadata"
grep -Fxq 'depend = systemd' "$work/filesystem.metadata"
if grep -Ex '/(bin|sbin|lib|lib64|usr/sbin|usr/lib/os-release|etc/resolv.conf)' "$work/filesystem.files"; then
    echo 'reliefos-filesystem claimed a file owned by Arch filesystem' >&2; exit 1
fi
[[ $("${pacman[@]}" -Q paru) == "$(pacman -Qp -- "${paru[0]}")" ]]
grep -Fxq '# locally customized' "$work/root/etc/paru.conf"
test -s "$work/root/etc/paru.conf.pacnew"
test -s "$work/root/usr/share/licenses/paru/LICENSE"

# Execute the installed binary against the Arch runtime as a non-root UID.
chmod 711 "$work"
install -d -o 65534 -g 65534 -m 700 "$work/user"
setpriv --reuid=65534 --regid=65534 --clear-groups --no-new-privs \
    env HOME="$work/user" "$work/root/usr/bin/paru" --version | grep -E '^paru v.+ - libalpm v[0-9]'

test ! -e "$work/root/usr/bin/xj380"
"${pacman[@]}" --cachedir "$work/cache-good" -S "${assumed_dependencies[@]}" --noscriptlet reliefos-xj380layer
for binary in xj380 xj380-gui; do
    test -x "$work/root/usr/bin/$binary"
    [[ $("${pacman[@]}" -Qoq -- "$work/root/usr/bin/$binary") == reliefos-xj380layer ]]
done
test -s "$work/root/usr/share/applications/xj380layer.desktop"
for locale in zh_CN ja; do
    catalog=$work/root/usr/share/locale/$locale/LC_MESSAGES/xj380layer.mo
    test -s "$catalog"
    [[ $("${pacman[@]}" -Qoq -- "$catalog") == reliefos-xj380layer ]]
done
xj380_archives=("$served"/reliefos-xj380layer-*.pkg.tar.zst)
[[ ${#xj380_archives[@]} == 1 ]]
bsdtar -xOf "${xj380_archives[0]}" .PKGINFO > "$work/xj380layer.metadata"
grep -Fxq 'depend = noto-fonts-cjk' "$work/xj380layer.metadata"
cc -nostdlib -static -no-pie -Wl,-Ttext=0x200000 -o "$work/user/xj380-entry.elf" /xj380-entry.S
xj380=(setpriv --reuid=65534 --regid=65534 --clear-groups --no-new-privs env
    "HOME=$work/user" "XDG_DATA_HOME=$work/user" "$work/root/usr/bin/xj380")
"${xj380[@]}" --import "$work/user/xj380-entry.elf" /user/xj380-entry.elf
status=0
output=$("${xj380[@]}" --offline --guest /user/xj380-entry.elf '' ' "literal"') || status=$?
[[ $status == 23 && $output == 'XJ380 ELF entry' ]]
"${xj380[@]}" --export /apps/system/fmanager/fmanager.elf "$work/user/fmanager.elf"
"${xj380[@]}" --export /apps/system/shell/shell.elf "$work/user/shell.elf"
(
    cd "$work/user"
    awk '$2 == "fmanager.elf" || $2 == "shell.elf"' \
        "$work/root/usr/share/licenses/xj380layer/SHA256SUMS" | sha256sum --check
)
printf 'testing RPR: optional XJ380Layer package, translations, font dependency, persistent ELF and bundled applications verified\n'

test -s "$work/root/usr/lib/libreliefos.so.2"
for app in calc fileman osver installer imageview minesweeper paint relieftodo \
    reliefcapture reliefclipboard reliefexcel reliefppt reliefword; do
    [[ $("${pacman[@]}" -Qoq -- "$work/root/usr/bin/$app") == "reliefos-$app" ]]
    test -s "$work/root/usr/share/applications/$app.desktop"
    test -s "$work/root/usr/share/icons/hicolor/48x48/apps/reliefos-$app.png"
    test -s "$work/root/usr/share/locale/zh_CN/LC_MESSAGES/$app.mo"
    test -s "$work/root/usr/share/locale/ja_JP/LC_MESSAGES/$app.mo"
done
for sprite in minesweeper-mine.bmp minesweeper-flag.bmp; do
    path=$work/root/usr/share/reliefos/resources/$sprite
    test -s "$path"
    [[ $("${pacman[@]}" -Qoq -- "$path") == reliefos-minesweeper ]]
done
for app in relieftodo reliefexcel reliefppt reliefword; do
    mime=$work/root/usr/share/mime/packages/$app.xml
    test -s "$mime"
    [[ $("${pacman[@]}" -Qoq -- "$mime") == "reliefos-$app" ]]
done
for app in paint reliefcapture reliefclipboard reliefppt; do
    "${pacman[@]}" -Qi "reliefos-$app" > "$work/$app.metadata"
    grep -Eq '^Depends On[[:space:]]*:.*libpng' "$work/$app.metadata"
done
autostart=$work/root/etc/xdg/autostart/reliefclipboard.desktop
test -s "$autostart"
[[ $("${pacman[@]}" -Qoq -- "$autostart") == reliefos-reliefclipboard ]]
grep -Fxq 'Exec=/usr/bin/reliefclipboard --daemon' "$autostart"
grep -Fxq 'TryExec=/usr/bin/reliefclipboard' "$autostart"
[[ $("${pacman[@]}" -Qoq -- "$work/root/usr/bin/reliefpackages") == reliefos-packages ]]
test -x "$work/root/usr/libexec/reliefos/package-transaction"
test -s "$work/root/usr/share/polkit-1/actions/org.reliefos.packages.policy"
test -s "$work/root/usr/share/locale/zh_CN/LC_MESSAGES/reliefpackages.mo"
test -s "$work/root/usr/share/locale/ja_JP/LC_MESSAGES/reliefpackages.mo"
"${pacman[@]}" -Qkk reliefos-boot
test -x "$work/root/usr/libexec/reliefos/kernel-bundle"
test -s "$work/root/usr/share/libalpm/hooks/90-reliefos-boot-update.hook"
set +e
LD_LIBRARY_PATH="$work/root/usr/lib" "$work/root/usr/libexec/reliefos/kernel-bundle" \
    --inspect "$work/root" missing > "$work/bundle.out" 2> "$work/bundle.err"
bundle_status=$?
set -e
[[ $bundle_status == 1 ]] && grep -Fq 'kernel-bundle: --inspect:' "$work/bundle.err"
updates=("$served"/reliefos-kernel-1.*-1-x86_64.pkg.tar.zst)
[[ ${#updates[@]} == 1 ]]
[[ $("${pacman[@]}" -Q reliefos-kernel) == "$(pacman -Qp -- "${updates[0]}")" ]]
dependency=$(bsdtar -xOf "${updates[0]}" .PKGINFO | sed -n 's/^depend = //p')
[[ $dependency == reliefos-kernel-*=1-1 ]]
"${pacman[@]}" -Q "${dependency%=*}" reliefos-kernel-previous
test -s "$work/root/usr/lib/modules/previous/rntImage"
keyrings=$work/root/usr/share/pacman/keyrings
cmp -- "/rpr/$repo.gpg" "$keyrings/$keyring.gpg"
grep -Fxq "$fingerprint:4:" "$keyrings/$keyring-trusted"
test -f "$keyrings/$keyring-revoked"
printf 'testing RPR: pacman installed signed packages, upgraded paru over HTTP and refused invalid trust/signatures\n'
