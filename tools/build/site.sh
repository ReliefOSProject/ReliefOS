#!/bin/bash
# Assemble a deployable site without access to the signing key or network host.
set -euo pipefail
source_root=$1
output=$2
site=$output/pages
iso=$output/images/reliefos-installer.iso
fail() { printf 'pages: %s\n' "$*" >&2; exit 1; }
# shellcheck source=/dev/null
source "$source_root/tools/build/arch-rpr-selection.sh"
snapshot='' fingerprint=''
reliefos_rpr_selection "$output" || fail 'expected a signed RPR snapshot and pinned fingerprint'
[[ -f $iso && ! -L $iso && -s $iso ]] || fail 'build the offline installer before Pages'
[[ $(<"$iso.rpr-snapshot") == "${snapshot##*/}" ]] || fail 'the installer ISO was assembled with another snapshot'
[[ ! -L $site && ! -L $site.previous ]] || fail 'unsafe Pages directory'
work=$(mktemp -d "$output/.pages.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT

mkdir -m 700 "$work/gpg"
key=$(gpg --no-options --homedir "$work/gpg" --batch --with-colons --show-keys "$snapshot/rpr.gpg" |
    awk -F: '$1 == "pub" {pub=1} $1 == "fpr" && pub {print $10; pub=0}')
[[ $key == "$fingerprint" ]] || fail 'repository public key does not match the pinned fingerprint'
gpgv --homedir "$work/gpg" --keyring "$snapshot/rpr.gpg" -- "$snapshot/rpr.db.sig" "$snapshot/rpr.db"
gpgv --homedir "$work/gpg" --keyring "$snapshot/rpr.gpg" -- "$snapshot/rpr.files.sig" "$snapshot/rpr.files"
manifest_digest=$(sha256sum "$snapshot/SHA256SUMS")
[[ ${manifest_digest%% *} == "${snapshot##*/}" ]] || fail 'snapshot manifest digest mismatch'
if [[ -e $snapshot/source-commit || -L $snapshot/source-commit ]]; then
    if [[ ! -f $snapshot/source-commit || -L $snapshot/source-commit ]] ||
        ! grep -Eq '^[0-9a-f]{64}  \./source-commit$' "$snapshot/SHA256SUMS"; then
        fail 'source commit is not a regular, checksummed snapshot member'
    fi
fi
(cd "$snapshot" && sha256sum --strict --quiet -c SHA256SUMS)

pages=$work/pages
mkdir -p "$pages"/{rpr,css,js,download}
cp -a -- "$snapshot/." "$pages/rpr/"
cp -- "$source_root/resources/pages/css/reliefos.css" "$pages/css/"
cp -- "$source_root/Documentation/_static/interface.css" "$pages/css/"
cp -- "$source_root/Documentation/_static/interface.js" "$pages/js/"
if [[ -z ${PAGES_INSTALLER_URL:-} ]]; then
    cp --reflink=auto -- "$iso" "$pages/download/"
fi
version=$(sed -n 's/^release_version=\([0-9.]*\)$/\1/p' "$source_root/configs/build-version")
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || fail 'invalid release version'
printf '#define RELIEFOS_KERNEL_VERSION "%s"\n' "$version" > "$work/build_info.h"
sh "$source_root/tools/build/download-page.sh" "$iso" "$work/build_info.h" "$pages"
sh "$source_root/tools/build/home-page.sh" "$work/build_info.h" "$pages"
sh "$source_root/tools/build/docs-page.sh" "$source_root/Documentation" \
    "$source_root/kernel/reliefnt/Documentation" "$pages/docs"
sh "$source_root/tools/build/rpr-index.sh" "$pages" "$fingerprint"

: > "$pages/.nojekyll"
printf '%s\n' "${snapshot##*/}" > "$pages/.site-complete"
if [[ -d $site.previous && ! -e $site ]]; then mv -- "$site.previous" "$site"; fi
rm -rf -- "$site.previous"
if [[ -e $site ]]; then mv -- "$site" "$site.previous"; fi
if ! mv -- "$pages" "$site"; then
    if [[ -d $site.previous ]]; then mv -- "$site.previous" "$site"; fi
    exit 1
fi
rm -rf -- "$site.previous"
