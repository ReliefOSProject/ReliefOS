#!/bin/bash
# Select a local, content-addressed RPR snapshot by its full primary key.
reliefos_rpr_selection() {
    local output=$1 requested selected file pointer
    fingerprint=${RPR_SIGNING_FINGERPRINT:-}; fingerprint=${fingerprint^^}
    [[ $fingerprint =~ ^[0-9A-F]{40}$ ]] || return 1
    requested=${RPR_SNAPSHOT:-}
    if [[ -z $requested ]]; then
        pointer=$output/rpr-testing/current-$fingerprint
        [[ -f $pointer && ! -L $pointer ]] || return 1
        selected=$(<"$pointer")
        [[ $selected =~ ^[0-9a-f]{64}$ ]] || return 1
        requested=$output/rpr-testing/$selected
    fi
    snapshot=$(realpath -e -- "$requested") || return 1
    [[ -d $snapshot && $snapshot == "$output/rpr-testing/${snapshot##*/}" &&
       ${snapshot##*/} =~ ^[a-f0-9]{64}$ ]] || return 1
    for file in rpr.gpg rpr.db rpr.db.sig rpr.files rpr.files.sig SHA256SUMS; do
        [[ -s $snapshot/$file && -f $snapshot/$file && ! -L $snapshot/$file ]] || return 1
    done
}
