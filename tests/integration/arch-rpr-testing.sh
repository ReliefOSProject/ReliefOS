#!/bin/bash
# End-to-end testing RPR gate. Owns a disposable signing key, never a release key.
set -euo pipefail
source_root=$(realpath -e -- "$(dirname -- "$0")/../..")
if (( $# < 1 || $# > 2 )) || [[ -n ${2:-} && $2 != --with-rootfs ]]; then
    printf 'usage: %s ARCH_OUTPUT [--with-rootfs]\n' "$0" >&2
    exit 2
fi
output=$(realpath -e -- "$1")
scratch=$(mktemp -d /tmp/reliefos-rpr.XXXXXXXX)
trap 'gpgconf --homedir "$scratch" --kill gpg-agent; rm -rf -- "$scratch"' EXIT

export RPR_GNUPGHOME=$scratch
export RPR_SIGNING_FINGERPRINT

gpg --no-options --homedir "$scratch" --batch --pinentry-mode loopback --passphrase '' \
    --quick-generate-key 'ReliefOS disposable testing RPR' ed25519 sign 1d
RPR_SIGNING_FINGERPRINT=$(gpg --no-options --homedir "$scratch" --batch --with-colons --fingerprint | \
    awk -F: '$1 == "fpr" && !seen++ {print $10}')

before=()
shopt -s nullglob
before=("$output/rpr-testing"/*/)
make -C "$source_root" O="$output" arch-rpr-testing

# Select the newly generated snapshot, not any old local development output.
snapshot=
for candidate in "$output/rpr-testing"/*/; do
    seen=0
    for old in "${before[@]}"; do
        if [[ $candidate == "$old" ]]; then seen=1; break; fi
    done
    if (( !seen )); then
        [[ -z $snapshot ]]
        snapshot=${candidate%/}
    fi
done
[[ -n $snapshot ]]
recipe_id=$(sha256sum "$source_root/tools/build/arch-root.Dockerfile")
image=reliefos-arch-build:${recipe_id%% *}

# Seed an older local version without requiring a historical RPR snapshot or
# weakening signature policy. Neither the fixture nor the key joins the RPR.
fixture=$scratch/previous
mkdir -p "$fixture/root/etc" "$fixture/root/usr/bin" "$fixture/packages"
cat > "$fixture/root/.PKGINFO" <<'PKG'
pkgname = paru
pkgbase = paru
pkgver = 0.0.0-1
pkgdesc = Disposable RPR upgrade fixture
arch = x86_64
size = 1
backup = etc/paru.conf
PKG
printf '#!/bin/sh\necho "fixture paru v0.0.0"\n' > "$fixture/root/usr/bin/paru"
chmod 755 "$fixture/root/usr/bin/paru"
printf '# previous defaults\n' > "$fixture/root/etc/paru.conf"
old=$fixture/packages/paru-0.0.0-1-x86_64.pkg.tar.gz
tar -czf "$old" -C "$fixture/root" .PKGINFO etc usr
gpg --no-options --homedir "$scratch" --batch --local-user "$RPR_SIGNING_FINGERPRINT" --detach-sign "$old"

docker run --rm --pull=never --read-only --network none \
    --tmpfs /tmp:rw,exec,nosuid,nodev,mode=1777 --env HOME=/tmp \
    --mount "type=bind,src=$snapshot,dst=/rpr,readonly,bind-recursive=disabled" \
    --mount "type=bind,src=$fixture/packages,dst=/previous,readonly,bind-recursive=disabled" \
    --mount "type=bind,src=$source_root/tools/build/arch-rpr-trust.sh,dst=/rpr-trust.sh,readonly" \
    --mount "type=bind,src=$source_root/tests/integration/arch-rpr-pacman.sh,dst=/check.sh,readonly" \
    "$image" bash /check.sh "$RPR_SIGNING_FINGERPRINT"

if [[ ${2:-} == --with-rootfs ]]; then
    RPR_SNAPSHOT=$snapshot make -C "$source_root" O="$output" arch-rootfs
    archive=$output/arch-rootfs/reliefos-systemd-rootfs.tar.zst
    test -s "$archive"
    docker run --rm --pull=never --log-driver=none --read-only --network none \
        --cap-drop=ALL --security-opt=no-new-privileges \
        --mount "type=bind,src=$archive,dst=/rootfs.tar.zst,readonly" \
        "$image" tar --zstd -tf /rootfs.tar.zst > "$scratch/members"
    for member in ./bin ./etc/os-release ./etc/machine-id ./sbin \
        ./usr/bin/init ./usr/lib/systemd/systemd ./usr/lib/udev/hwdb.bin \
        ./var/lib/systemd/catalog/database ./var/lib/pacman/local/; do
        grep -Fxq "$member" "$scratch/members"
    done
    if grep -Eq '^\./((dev|proc|run|sys)/.+|etc/pacman\.d/gnupg(/|$)|var/lib/(dbus/machine-id|pacman/sync)(/|$)|var/cache/pacman/pkg/.+)' "$scratch/members"; then
        printf 'rootfs archive contains temporary mounts, bootstrap state or cached packages\n' >&2
        exit 1
    fi
fi
