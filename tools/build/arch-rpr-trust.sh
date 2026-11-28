#!/bin/bash
# Bootstrap a disposable pacman trust store from a fingerprint pinned elsewhere.
set -euo pipefail
export LC_ALL=C
if (( $# != 3 )); then
    printf 'usage: %s PUBLIC_KEY EXPECTED_PRIMARY_FINGERPRINT PACMAN_GPGDIR\n' "$0" >&2
    exit 2
fi
key=$(realpath -e -- "$1")
fingerprint=${2^^}
gpgdir=$3
fail() { printf 'arch-rpr-trust: %s\n' "$*" >&2; exit 1; }
[[ $fingerprint =~ ^[0-9A-F]{40}$ ]] || fail 'expected a full primary fingerprint'
[[ -f $key && $gpgdir == /* && ! -e $gpgdir && ! -L $gpgdir ]] || fail 'use a regular public key and a new absolute pacman keyring path'
verify=$(mktemp -d /tmp/reliefos-trust.XXXXXXXX)
trap 'rm -rf -- "$verify"' EXIT
# Check the same file that will be imported, even if the input file can change.
cp -- "$key" "$verify/key.gpg"
primary=$(gpg --no-options --homedir "$verify" --batch --with-colons --fingerprint --show-keys "$verify/key.gpg" |
    awk -F: '$1 == "pub" {primary = 1} $1 == "fpr" && primary {print $10; primary = 0}')
[[ $primary == "$fingerprint" ]] || fail 'public key does not match the pinned fingerprint'
pacman-key --gpgdir "$gpgdir" --init
pacman-key --gpgdir "$gpgdir" --add "$verify/key.gpg"
pacman-key --gpgdir "$gpgdir" --lsign-key "$fingerprint"
