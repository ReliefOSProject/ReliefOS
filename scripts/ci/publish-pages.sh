#!/usr/bin/env bash
# Sign an existing build, then prepare and publish its public release artifacts.
set -euo pipefail
operation=${1:?sign, assemble or upload required}
output=$(realpath -e -- "${2:?build output required}")
iso=$output/images/reliefos-installer.iso
tag_file=$output/ci/installer-release-tag
fingerprint=${RPR_SIGNING_FINGERPRINT:-}
export RPR_SIGNING_FINGERPRINT=${fingerprint^^}
[[ $RPR_SIGNING_FINGERPRINT =~ ^[0-9A-F]{40}$ ]] || {
    echo 'Set RPR_SIGNING_FINGERPRINT in GitHub environment github-pages' >&2; exit 1
}

case $operation in
    sign)
        : "${RPR_SIGNING_KEY_B64:?set the GitHub environment secret RPR_SIGNING_KEY_B64}"
        sh tools/build/reliefnt-release-guard.sh "$PWD" "$PWD/kernel/reliefnt" kernel/reliefnt
        export RPR_GNUPGHOME
        RPR_GNUPGHOME=$(mktemp -d "${RUNNER_TEMP:-/tmp}/rpr-key.XXXXXXXX")
        trap 'gpgconf --homedir "$RPR_GNUPGHOME" --kill all; rm -rf -- "$RPR_GNUPGHOME"' EXIT
        printf '%s' "$RPR_SIGNING_KEY_B64" | base64 --decode |
            gpg --no-options --batch --homedir "$RPR_GNUPGHOME" --import
        unset RPR_SIGNING_KEY_B64
        bash scripts/ci/restore-rpr.sh restore "$output"
        if [[ -f $output/ci/previous-rpr ]]; then
            previous=$(<"$output/ci/previous-rpr")
            [[ $previous =~ ^[a-f0-9]{64}$ ]]
            if [[ $(<"$output/rpr-testing/$previous/source-commit") == "$GITHUB_SHA" ]]; then
                echo 'This source commit is already deployed.'
                printf 'rpr-%s\n' "$previous" > "$tag_file"
                echo 'deployed=true' >> "$GITHUB_OUTPUT"
                exit 0
            fi
        fi
        make O="$output" rpr-testing
        echo 'publish=true' >> "$GITHUB_OUTPUT"
        ;;
    assemble)
        snapshot=$(<"$output/rpr-testing/current-$RPR_SIGNING_FINGERPRINT")
        [[ $snapshot =~ ^[a-f0-9]{64}$ ]]
        tag=rpr-$snapshot
        mkdir -p -- "$output/ci"
        printf '%s\n' "$tag" > "$tag_file"
        export PAGES_INSTALLER_URL="https://github.com/$GITHUB_REPOSITORY/releases/download/$tag/reliefos-installer.iso"
        make O="$output" installer
        make O="$output" pages
        bash scripts/ci/restore-rpr.sh retain "$output"
        [[ $(<"$output/pages/rpr/source-commit") == "$GITHUB_SHA" ]]
        iso_bytes=$(stat -c %s -- "$iso")
        test "$iso_bytes" -lt 2147483648 || { echo 'Installer exceeds the GitHub Release asset limit' >&2; exit 1; }
        pages_usage=$(du --apparent-size --bytes -s -- "$output/pages")
        IFS=$'\t' read -r pages_bytes _ <<< "$pages_usage"
        test "$pages_bytes" -le 1000000000 || { echo 'Production site exceeds the GitHub Pages 1 GB limit' >&2; exit 1; }
        ;;
    upload)
        tag=$(<"$tag_file")
        [[ $tag =~ ^rpr-[a-f0-9]{64}$ ]]
        digest=$(sha256sum -- "$iso")
        if ! gh release view "$tag" --repo "$GITHUB_REPOSITORY" >/dev/null 2>&1; then
            notes=$output/ci/installer-release.md
            printf 'Offline installer for signed RPR snapshot %s built from ReliefOS %s.\n\nSHA-256 %s\n' \
                "${tag#rpr-}" "$GITHUB_SHA" "${digest%% *}" > "$notes"
            gh release create "$tag" "$iso" --repo "$GITHUB_REPOSITORY" --target "$GITHUB_SHA" \
                --title "ReliefOS rolling installer ${GITHUB_SHA:0:12}" --notes-file "$notes" --latest=false
        fi
        published=$(gh api "repos/$GITHUB_REPOSITORY/releases/tags/$tag" \
            --jq '.assets[] | select(.name == "reliefos-installer.iso" and .state == "uploaded") | .digest')
        [[ $published == "sha256:${digest%% *}" ]] || { echo 'Release installer checksum mismatch' >&2; exit 1; }
        ;;
    *) echo "Unknown publication operation: $operation" >&2; exit 2 ;;
esac
