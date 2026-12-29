#!/bin/sh
# Generate the ReliefOS site home page at the Pages root.
#
# Use the build artifact's version and base-path-independent navigation.
set -eu
[ "$#" = 2 ] || exit 2
build=$1 output=$2
version=$(sed -n 's/^#define RELIEFOS_KERNEL_VERSION "\([0-9.]*\)"$/\1/p' "$build")
printf '%s\n' "$version" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$' || { echo 'invalid release version' >&2; exit 1; }
# shellcheck source=/dev/null
. "$(dirname "$0")/site-common.sh"

for language in zh-CN en ja; do
    site_use_language "$language"
    page=$output/$(site_page_path "$language" index.html)
    mkdir -p "$(dirname "$page")"
    {
    site_page_begin index.html ReliefOS
    cat <<HTML
<section class="bg-body border rounded-4 overflow-hidden mb-4 mb-lg-5">
<div class="row g-0 align-items-stretch">
<div class="col-lg-7 d-flex flex-column justify-content-center align-items-start p-4 p-sm-5">
<p class="small fw-semibold text-primary-emphasis mb-3">$(site_text latest_version) <span class="font-monospace">$version</span></p>
<h1 class="display-2 fw-bold mb-3">ReliefOS</h1>
<p class="lead text-body-secondary mb-4">$(site_text tagline)</p>
<div class="d-flex flex-wrap gap-2">
<a class="btn btn-primary btn-lg" href="$(site_ui_href download/index.html)">$(site_text download_title)</a>
<a class="btn btn-outline-primary btn-lg" href="$(site_docs_href)">$(site_text docs)</a>
</div>
</div>
<div class="col-lg-5 d-flex justify-content-center align-items-center bg-primary-subtle p-3 p-lg-4" aria-hidden="true">
<img class="img-fluid" src="$(site_asset_href logo.png)" width="260" height="260" alt="">
</div>
</div>
</section>
<section aria-labelledby="explore">
<h2 class="h3 mb-3" id="explore">$(site_text get_started)</h2>
<div class="row row-cols-1 row-cols-md-3 g-3">
<div class="col"><div class="card h-100">
<div class="card-body p-4">
<h3 class="h5"><a class="stretched-link link-underline-opacity-0 link-underline-opacity-100-hover" href="$(site_ui_href rpr/index.html)">$(site_text rpr_title)</a></h3>
<p class="text-body-secondary mb-0">$(site_text rpr_summary)</p>
</div>
</div></div>
<div class="col"><div class="card h-100">
<div class="card-body p-4">
<h3 class="h5"><a class="stretched-link link-underline-opacity-0 link-underline-opacity-100-hover" href="$(site_docs_href)">$(site_text docs_title)</a></h3>
<p class="text-body-secondary mb-0">$(site_text docs_summary)</p>
</div>
</div></div>
<div class="col"><div class="card h-100">
<div class="card-body p-4">
<h3 class="h5"><a class="stretched-link link-underline-opacity-0 link-underline-opacity-100-hover" href="https://github.com/ReliefOSProject/ReliefOS">$(site_text source)</a></h3>
<p class="text-body-secondary mb-0">$(site_text source_summary)</p>
</div>
</div></div>
</div>
</section>
HTML
    site_page_end
    } > "$page"
done
