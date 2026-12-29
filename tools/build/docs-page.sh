#!/bin/sh
# Publish separate manuals from the system and kernel repositories.
set -efu
case $# in
    3) site_portal_only=true ;;
    4) [ "$4" = --website ] || exit 2; site_portal_only=false ;;
    *) exit 2 ;;
esac
os_docs=$1 nt_docs=$2 output=$3
if [ ! -f "$os_docs/index.rst" ] || [ ! -f "$nt_docs/index.rst" ]; then
    echo 'both ReliefOS and ReliefNT documentation sources are required' >&2; exit 1;
fi
os_docs=$(CDPATH='' cd -- "$os_docs" && pwd -P)
nt_docs=$(CDPATH='' cd -- "$nt_docs" && pwd -P)
[ "$os_docs" != "$nt_docs" ] || {
    echo 'ReliefOS and ReliefNT must use separate documentation sources' >&2; exit 1;
}
case "$output" in ''|/|.|..) exit 1 ;; esac
[ ! -L "$output" ] || exit 1
if [ -e "$output" ] && [ ! -f "$output/.reliefos-docs-portal" ]; then
    echo 'refusing to replace an unowned documentation portal' >&2; exit 1
fi
mkdir -p "$(dirname "$output")"
work=$(mktemp -d "$output.new.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
mkdir -p "$work/portal"
sh "$(dirname "$os_docs")/scripts/build-docs.sh" "$os_docs" "$work/portal/reliefos"
sh "$(dirname "$nt_docs")/scripts/build-docs.sh" "$nt_docs" "$work/portal/reliefnt"
scripts=$(dirname "$0")
# shellcheck source=/dev/null
. "$scripts/site-common.sh"
site_install_assets "$scripts/../.." "$work/portal/assets"
for language in zh-CN en ja; do
    site_use_language "$language"
    page=$(site_page_path "$language" docs/index.html)
    page=$work/portal/${page#docs/}
    mkdir -p "$(dirname "$page")"
    {
        site_page_begin docs/index.html "$(site_message docs_title) · ReliefOS" "$site_portal_only"
        site_intro docs_title manuals_description
        cat <<HTML
<div class="row row-cols-1 row-cols-md-2 g-3">
<div class="col">
<section class="card h-100">
<div class="card-body p-4 p-lg-5">
<h2 class="h4"><a class="stretched-link link-underline-opacity-0 link-underline-opacity-100-hover" href="$(site_docs_href reliefos)">ReliefOS</a></h2>
<p class="text-body-secondary mb-0">$(site_text os_manual)</p>
</div>
</section>
</div>
<div class="col">
<section class="card h-100">
<div class="card-body p-4 p-lg-5">
<h2 class="h4"><a class="stretched-link link-underline-opacity-0 link-underline-opacity-100-hover" href="$(site_docs_href reliefnt)">ReliefNT</a></h2>
<p class="text-body-secondary mb-0">$(site_text nt_manual)</p>
</div>
</section>
</div>
</div>
HTML
        site_page_end
    } > "$page"
done
: > "$work/portal/.reliefos-docs-portal"
if [ -d "$output.previous" ] && [ ! -e "$output" ]; then
    [ -f "$output.previous/.reliefos-docs-portal" ] || exit 1
    mv "$output.previous" "$output"
fi
if [ -e "$output.previous" ]; then
    [ -f "$output.previous/.reliefos-docs-portal" ] || exit 1
    rm -rf "$output.previous"
fi
if [ -e "$output" ]; then mv "$output" "$output.previous"; fi
mv "$work/portal" "$output"
rm -rf "$output.previous"
