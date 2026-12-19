#!/bin/sh
# Render human entry points next to the unchanged pacman repository URLs.
set -eu
output=$1 fingerprint=$2
scripts=$(dirname "$0")
# shellcheck source=/dev/null
. "$scripts/site-common.sh"
source_commit=
if [ -f "$output/rpr/source-commit" ]; then
    source_commit=$(cat "$output/rpr/source-commit")
    case $source_commit in
        ''|*[!0123456789abcdef]*) printf '%s\n' 'rpr-index: invalid source commit' >&2; exit 1 ;;
    esac
    case ${#source_commit} in
        40|64) ;;
        *) printf '%s\n' 'rpr-index: invalid source commit length' >&2; exit 1 ;;
    esac
fi
for language in zh-CN en ja; do
    site_use_language "$language"
    page=$output/$(site_page_path "$language" rpr/index.html)
    mkdir -p "$(dirname "$page")"
    {
        site_page_begin rpr/index.html RPR "ReliefOS Package Repository"
        printf '<p>%s</p>\n' "$(site_text rpr_summary)"
        if [ -n "$source_commit" ]; then
            printf '<p>%s: <a href="https://github.com/ReliefOSProject/ReliefOS/commit/%s"><code>%.12s</code></a></p>\n' \
                "$(site_text rpr_source_commit)" "$source_commit" "$source_commit"
        else
            printf '<p>%s: %s</p>\n' "$(site_text rpr_source_commit)" "$(site_text rpr_source_commit_missing)"
        fi
        printf '<p>OpenPGP: <code data-copy="OpenPGP">%s</code></p>\n' "$fingerprint"
        printf '<ul>\n'
        for member in rpr.gpg rpr.db rpr.db.sig rpr.files rpr.files.sig SHA256SUMS; do
            printf '<li><a href="%s">%s</a></li>\n' "$(site_href "rpr/$member")" "$member"
        done
        printf '</ul><p><code>pacman -Syu</code></p>\n'
        python3 "$scripts/rpr-packages.py" "$output/rpr/rpr.db" "$source_commit" \
            --title "$(site_message packages)" \
            --download-size "$(site_message rpr_download_size)" \
            --dependencies "$(site_message rpr_dependencies)" \
            --optional-dependencies "$(site_message rpr_optional_dependencies)" \
            --changelog "$(site_message rpr_changes)" \
            --no-changes "$(site_message rpr_no_changes)"
        site_page_end
    } > "$page"
done
