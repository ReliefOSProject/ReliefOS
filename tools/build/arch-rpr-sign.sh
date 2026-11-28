#!/bin/bash
# Stage one downloadable testing snapshot. Only host GnuPG sees private keys.
set -euo pipefail
export LC_ALL=C
source_root=$1
output=$2
image=$3
identity=$4
repo=reliefos-testing

fail() { printf 'arch-rpr-testing: %s\n' "$*" >&2; exit 1; }
for tool in gpg gpgv; do
    command -v "$tool" >/dev/null || fail "missing host tool: $tool"
done
home=$(realpath -e -- "${RPR_GNUPGHOME:?use a dedicated GnuPG signing home}")
fingerprint=${RPR_SIGNING_FINGERPRINT:?set the full primary signing-key fingerprint}
fingerprint=${fingerprint^^}
[[ $fingerprint =~ ^[0-9A-F]{40}$ ]] || fail 'expected the full primary signing-key fingerprint'
[[ -d $home && -O $home && $(stat -c %a -- "$home") == 700 ]] || fail 'expected a caller-owned mode 0700 GnuPG home'
[[ $home/ != "$source_root/"* && $home/ != "$output/"* ]] || fail 'keep the signing home outside the checkout and build output'
gpg=(gpg --no-options --homedir "$home" --batch)
primary=$("${gpg[@]}" --with-colons --fingerprint --list-secret-keys "$fingerprint" |
    awk -F: '$1 == "sec" {primary = 1} $1 == "fpr" && primary {print $10; primary = 0}')
[[ $primary == "$fingerprint" ]] || fail 'specified primary private key is unavailable'

shopt -s nullglob
inputs=()
archives=()
for package in libreliefos:x86_64 paru:x86_64 reliefos-filesystem:any; do
    name=${package%:*}
    arch=${package#*:}
    candidates=("$output"/packages/arch/"$name"-*-"$arch".pkg.tar.zst)
    [[ ${#candidates[@]} == 1 && -f ${candidates[0]} && ! -L ${candidates[0]} ]] ||
        fail "expected exactly one regular $name archive; run arch-build in this output"
    [[ ${candidates[0]##*/} =~ ^[A-Za-z0-9._+-]+$ ]] || fail 'invalid package filename'
    inputs+=("${candidates[0]}")
    archives+=("${candidates[0]##*/}")
done

work=$(mktemp -d "$output/.rpr-testing.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
site=$work/site
public=$site/$repo.gpg
mkdir -m 755 -- "$site"
mkdir -m 700 -- "$work/verify"
"${gpg[@]}" --export-options export-minimal --export "$fingerprint" > "$public"
[[ -s $public ]] || fail 'public-key export is empty'
printf '%s:4:\n' "$fingerprint" > "$work/$repo-trusted"
: > "$work/$repo-revoked"
cp -- "$public" "$work/$repo.gpg"
cp -- "${inputs[@]}" "$site/"

# Mount only the recipe and scratch data, not the outer O, Git, or signing home.
arch() {
    docker run --rm --pull=never --platform=linux/amd64 --read-only --network none \
        --cap-drop=ALL --security-opt=no-new-privileges --user "$identity" \
        --tmpfs /tmp:rw,nosuid,nodev,mode=1777 --env HOME=/tmp \
        --mount "type=bind,src=$work,dst=/rpr-work,bind-recursive=disabled" \
        --mount "type=bind,src=$source_root/packages/arch/reliefos-testing-keyring,dst=/keyring,readonly,bind-recursive=disabled" \
        --workdir /rpr-work/site "$image" "$@"
}
arch env "SOURCE_DATE_EPOCH=$(git -C "$source_root" show -s --format=%ct HEAD)" \
    RELIEFOS_TESTING_KEYRING_DIR=/rpr-work \
    makepkg --dir /keyring --nocolor --nosign \
    SRCDEST=/rpr-work BUILDDIR=/rpr-work/build PKGDEST=/rpr-work/site

keyrings=("$site"/reliefos-testing-keyring-*-any.pkg.tar.zst)
[[ ${#keyrings[@]} == 1 ]] || fail 'keyring packaging did not produce one archive'
archives+=("${keyrings[0]##*/}")
arch repo-add --nocolor "$repo.db.tar.gz" "${archives[@]}"
# Publish ordinary files so static HTTP hosts need not support symlink aliases.
for kind in db files; do
    mv -fT -- "$site/$repo.$kind.tar.gz" "$site/$repo.$kind"
done

for file in "${archives[@]}" "$repo.db" "$repo.files"; do
    "${gpg[@]}" --local-user "$fingerprint" --output "$site/$file.sig" --detach-sign -- "$site/$file"
    gpgv --homedir "$work/verify" --keyring "$public" -- "$site/$file.sig" "$site/$file"
done
(cd -- "$site" && sha256sum -- ./*) > "$work/SHA256SUMS"
id=$(sha256sum -- "$work/SHA256SUMS")
mv -- "$work/SHA256SUMS" "$site/"
parent=$output/rpr-testing
[[ ! -L $parent ]] || fail 'refusing a symlinked snapshot directory'
mkdir -p -- "$parent"
snapshot=$parent/${id%% *}
if [[ -e $snapshot || -L $snapshot ]]; then
    [[ -d $snapshot && ! -L $snapshot ]] || fail 'snapshot path is not a regular directory'
    diff -qr -- "$site" "$snapshot" || fail 'snapshot already exists with different contents'
else
    mv -T -- "$site" "$snapshot"
fi
printf 'arch-rpr-testing: snapshot %s\n' "$snapshot"
