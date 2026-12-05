#!/usr/bin/env bash
# Seed the publisher with the previous public snapshot and retain its package URLs.
set -euo pipefail
export LC_ALL=C
operation=${1:?restore or retain required}
output=${2:?build output required}
fingerprint=${RPR_SIGNING_FINGERPRINT:?production fingerprint required}
fingerprint=${fingerprint^^}
[[ $fingerprint =~ ^[0-9A-F]{40}$ ]]
history=$output/ci/previous-rpr
parent=$output/rpr-testing

fail() { printf 'RPR history: %s\n' "$*" >&2; exit 1; }

case $operation in
    restore)
        url=${RPR_SERVER_URL:?production RPR URL required}
        url=${url%/}
        [[ $url == https://?* ]] || fail 'expected an HTTPS repository URL'
        mkdir -p -- "$parent" "$output/ci"
        work=$(mktemp -d "$parent/.previous.XXXXXXXX")
        trap 'rm -rf -- "$work"' EXIT
        curl_options=(--silent --show-error --location --proto '=https' --proto-redir '=https'
            --connect-timeout 15 --max-time 300 --retry 3)
        manifest=$work/SHA256SUMS
        code=$(curl "${curl_options[@]}" --output "$manifest" --write-out '%{http_code}' "$url/SHA256SUMS")
        if [[ $code == 404 ]]; then
            code=$(curl "${curl_options[@]}" --head --output /dev/null --write-out '%{http_code}' "$url/rpr.db")
            [[ $code == 404 ]] || fail 'published database exists without its checksum manifest'
            printf 'No previous pacman repository at %s\n' "$url"
            exit 0
        fi
        [[ $code == 200 ]] || fail "could not fetch the published manifest (HTTP $code)"
        entry='^[a-f0-9]{64}  \./(source-commit|kernel-history(\.sig)?|rpr\.gpg|rpr\.(db|files)(\.sig)?|[A-Za-z0-9._+-]+\.pkg\.tar\.zst(\.sig)?)$'
        declare -A members=()
        while IFS= read -r line; do
            [[ $line =~ $entry ]] || fail 'published checksum manifest contains an invalid entry'
            member=${BASH_REMATCH[1]}
            [[ ! ${members[$member]+seen} ]] || fail "duplicate entry: $member"
            members[$member]=1
        done < "$manifest"
        for member in source-commit rpr.gpg rpr.db rpr.db.sig rpr.files rpr.files.sig; do
            [[ ${members[$member]+seen} ]] || fail "missing manifest entry: $member"
        done
        for member in "${!members[@]}"; do
            curl "${curl_options[@]}" --fail --output "$work/$member" "$url/$member"
        done
        (cd -- "$work" && sha256sum --strict --quiet -c SHA256SUMS)
        gpg_home=$(mktemp -d "${RUNNER_TEMP:-/tmp}/rpr-verify.XXXXXXXX")
        trap 'rm -rf -- "$work" "$gpg_home"' EXIT
        found=$(gpg --no-options --homedir "$gpg_home" --batch --with-colons --show-keys "$work/rpr.gpg" |
            awk -F: '$1 == "pub" {primary = 1} $1 == "fpr" && primary {print $10; primary = 0}')
        [[ $found == "$fingerprint" ]] || fail 'published public key does not match the production fingerprint'
        for index in rpr.db rpr.files; do
            gpgv --homedir "$gpg_home" --keyring "$work/rpr.gpg" -- "$work/$index.sig" "$work/$index"
        done
        snapshot=$(sha256sum -- "$manifest")
        snapshot=${snapshot%% *}
        mv -T -- "$work" "$parent/$snapshot"
        printf '%s\n' "$snapshot" > "$parent/current-$fingerprint"
        printf '%s\n' "$snapshot" > "$history"
        ;;
    retain)
        [[ -f $history ]] || exit 0
        snapshot=$(<"$history")
        [[ $snapshot =~ ^[a-f0-9]{64}$ ]] || fail 'invalid previous snapshot identity'
        previous=$parent/$snapshot
        current=$output/pages/rpr
        [[ -d $current && -f $current/rpr.db ]] || fail 'assemble the new Pages snapshot first'
        kernel_history=$previous/kernel-history
        if [[ -f $kernel_history ]]; then
            gpgv --keyring "$previous/rpr.gpg" -- "$kernel_history.sig" "$kernel_history"
        else
            # First bounded publication: the new history includes the previous
            # active kernel; do not reintroduce every legacy historical payload.
            kernel_history=$current/kernel-history
            [[ -f $kernel_history ]] || fail 'missing bounded kernel history'
            gpgv --keyring "$current/rpr.gpg" -- "$kernel_history.sig" "$kernel_history"
        fi
        shopt -s nullglob
        for package in "$previous"/*.pkg.tar.zst; do
            name=${package##*/}
            if [[ $name =~ ^reliefos-kernel-.*-[0-9a-f]{64}-1-1-x86_64\.pkg\.tar\.zst$ ]] &&
                ! grep -Fxq -- "$name" "$kernel_history"; then
                continue
            fi
            if [[ -e $current/$name ]]; then
                cmp -s -- "$package" "$current/$name" || fail "package changed without a new filename: $name"
                continue
            fi
            gpgv --keyring "$previous/rpr.gpg" -- "$package.sig" "$package"
            cp -- "$package" "$package.sig" "$current/"
        done
        ;;
    *) fail "unknown operation: $operation" ;;
esac
