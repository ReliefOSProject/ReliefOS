#!/bin/bash
# End-to-end testing RPR gate. Owns a disposable signing key, never a release key.
set -euo pipefail
source_root=$(realpath -e -- "$(dirname -- "$0")/../..")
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

docker run --rm --pull=never --read-only --network none \
    --tmpfs /tmp:rw,nosuid,nodev,mode=1777 --env HOME=/tmp \
    --mount "type=bind,src=$snapshot,dst=/rpr,readonly,bind-recursive=disabled" \
    --mount "type=bind,src=$source_root/tools/build/arch-rpr-trust.sh,dst=/rpr-trust.sh,readonly" \
    --mount "type=bind,src=$source_root/tests/integration/arch-rpr-pacman.sh,dst=/check.sh,readonly" \
    "$image" bash /check.sh "$RPR_SIGNING_FINGERPRINT"
