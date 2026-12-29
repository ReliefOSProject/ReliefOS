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
        site_page_begin rpr/index.html "$(site_message rpr_title)"
        site_intro rpr_title rpr_summary
        cat <<HTML
<div class="row g-4">
<div class="col-lg-4">
<section class="card mb-3" aria-labelledby="repo-details">
<div class="card-body p-4">
<h2 class="h5" id="repo-details">$(site_text rpr_details)</h2>
<dl class="mb-3">
<dt class="small text-body-secondary">$(site_text rpr_source_commit)</dt>
HTML
        if [ -n "$source_commit" ]; then
            printf '<dd><a href="https://github.com/ReliefOSProject/ReliefOS/commit/%s"><code>%.12s</code></a></dd>\n' \
                "$source_commit" "$source_commit"
        else
            printf '<dd>%s</dd>\n' "$(site_text rpr_source_commit_missing)"
        fi
        cat <<HTML
<dt class="small text-body-secondary">OpenPGP</dt>
<dd class="text-break"><code data-copy="OpenPGP">$fingerprint</code></dd>
</dl>
<pre>pacman -Syu</pre>
</div>
</section>
<section class="card" aria-labelledby="repo-files">
<div class="card-body p-4">
<h2 class="h5 mb-0" id="repo-files">$(site_text rpr_files)</h2>
</div>
<div class="list-group list-group-flush">
HTML
        for member in rpr.gpg rpr.db rpr.db.sig rpr.files rpr.files.sig SHA256SUMS; do
            printf '<a class="list-group-item list-group-item-action font-monospace" href="%s">%s</a>\n' \
                "$(site_href "rpr/$member")" "$member"
        done
        printf '</div>\n</section>\n</div>\n<div class="col-lg-8">\n'
        python3 "$scripts/rpr-packages.py" "$output/rpr/rpr.db" "$source_commit" \
            --title "$(site_message packages)" \
            --download-size "$(site_message rpr_download_size)" \
            --dependencies "$(site_message rpr_dependencies)" \
            --optional-dependencies "$(site_message rpr_optional_dependencies)" \
            --changelog "$(site_message rpr_changes)" \
            --no-changes "$(site_message rpr_no_changes)"
        printf '</div>\n</div>\n'
        site_page_end
    } > "$page"
done
