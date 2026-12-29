#!/bin/sh
# Generate the /download/ page and its SHA256SUMS from the real installer ISO.
#
# The page is a static build artifact: the ISO hash, size and version are
# computed here from the file that will actually be published, so what the page
# shows can never disagree with the downloadable file (plan §28, §46.B). The
# Local builds use a relative link. Pages can link to the same ISO on GitHub Releases.
set -eu
[ "$#" = 3 ] || exit 2
iso=$1 build=$2 output=$3
# output is the site root; the download page lives in <output>/download.
site=$output
[ -s "$iso" ] || { echo "missing installer ISO $iso" >&2; exit 1; }
[ "${iso##*/}" = reliefos-installer.iso ] || {
    echo "installer ISO must be named reliefos-installer.iso: $iso" >&2
    exit 1
}
version=$(sed -n 's/^#define RELIEFOS_KERNEL_VERSION "\([0-9.]*\)"$/\1/p' "$build")
printf '%s\n' "$version" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$' || { echo 'invalid release version' >&2; exit 1; }
# shellcheck source=/dev/null
. "$(dirname "$0")/site-common.sh"

mkdir -p "$site/download"
name=${iso##*/}
if [ -n "${PAGES_INSTALLER_URL:-}" ]; then
    case $PAGES_INSTALLER_URL in
        *[!a-zA-Z0-9.:/_-]*) echo 'invalid external installer URL' >&2; exit 1 ;;
    esac
    printf '%s\n' "$PAGES_INSTALLER_URL" | grep -Eq '^https://[a-zA-Z0-9./_-]+/reliefos-installer\.iso$' || {
        echo 'invalid external installer URL' >&2; exit 1
    }
fi
size=$(stat -c %s "$iso")
iso_hash=$(sha256sum "$iso" | cut -d' ' -f1)
# SHA256SUMS lists the bare filename so `sha256sum -c` runs inside download/.
printf '%s  %s\n' "$iso_hash" "$name" > "$site/download/SHA256SUMS"

for language in zh-CN en ja; do
    site_use_language "$language"
    page=$site/$(site_page_path "$language" download/index.html)
    mkdir -p "$(dirname "$page")"
    {
    site_page_begin download/index.html "$(site_message download_title)"
    site_intro download_title download_summary
    download_href=${PAGES_INSTALLER_URL:-$(site_href "download/$name")}
    cat <<HTML
<div class="row g-3 mb-5">
<div class="col-lg-5">
<section class="card h-100" aria-labelledby="installer-image">
<div class="card-body p-4 d-flex flex-column align-items-start">
<h2 class="h4 mb-3" id="installer-image">$(site_text installer_iso)</h2>
<dl class="row w-100 mb-3">
<dt class="col-sm-4">$(site_text version)</dt><dd class="col-sm-8">$version</dd>
<dt class="col-sm-4">$(site_text file)</dt><dd class="col-sm-8 font-monospace text-break">$name</dd>
<dt class="col-sm-4">$(site_text architecture)</dt><dd class="col-sm-8">x86_64</dd>
<dt class="col-sm-4">$(site_text size)</dt><dd class="col-sm-8">$(site_bytes_human "$size")</dd>
</dl>
<a class="btn btn-primary mt-auto" href="$download_href">$(site_text download)</a>
</div>
</section>
</div>
<div class="col-lg-7">
<section class="card h-100" aria-labelledby="checksums">
<div class="card-body p-4">
<h2 class="h4 mb-3" id="checksums">$(site_text verify_download)</h2>
<p class="font-monospace text-break"><code data-copy="SHA256">$iso_hash</code></p>
<p class="text-body-secondary">$(site_text checksum_help)</p>
<pre>sha256sum -c SHA256SUMS</pre>
<a class="btn btn-outline-primary btn-sm" href="$(site_href download/SHA256SUMS)">SHA256SUMS</a>
</div>
</section>
</div>
</div>
<section class="mb-5" aria-labelledby="system-requirements">
<h2 class="h3" id="system-requirements">$(site_text system_requirements)</h2>
<p class="text-body-secondary">$(site_text requirements_reference)</p>
<div class="row row-cols-1 row-cols-lg-2 g-3">
HTML
    # The reference minimum follows tools/test_installer_accounts_qemu.py.
    for configuration in minimum recommended; do
        cat <<HTML
<div class="col"><div class="card h-100"><div class="table-responsive">
<table class="table caption-top table-striped align-middle requirements mb-0">
<caption class="px-3 py-3 fw-semibold text-body">$(site_text "${configuration}_configuration")</caption>
<thead><tr><th scope="col">$(site_text hardware_component)</th><th scope="col">$(site_text hardware_requirement)</th></tr></thead>
<tbody>
HTML
        for component in cpu memory storage graphics display firmware; do
            printf '<tr><th scope="row">%s</th><td>%s</td></tr>\n' \
                "$(site_text "hardware_$component")" "$(site_text "${configuration}_$component")"
        done
        printf '</tbody>\n</table>\n</div></div></div>\n'
    done
    cat <<HTML
</div>
</section>
<section class="card" aria-labelledby="before-installing">
<div class="card-body p-4">
<h2 class="h3" id="before-installing">$(site_text before_installing)</h2>
<ul>
<li class="mb-2">$(site_text installation_profiles)</li>
<li class="mb-2">$(site_text installation_media)</li>
<li class="mb-2">$(site_text installation_backup)</li>
<li class="mb-2">$(site_text installation_storage)</li>
<li class="mb-2">$(site_text installation_secure_boot)</li>
<li>$(site_text installation_network)</li>
</ul>
<p>$(site_text system_updates)</p>
<pre>sudo pacman -Syu</pre>
<p>$(site_text hardware_compatibility)</p>
<div class="d-flex flex-wrap gap-2">
<a class="btn btn-outline-primary btn-sm" href="$(site_docs_href reliefos admin-guide/installation.html)">$(site_text installation_guide)</a>
<a class="btn btn-outline-primary btn-sm" href="$(site_docs_href reliefos admin-guide/limitations.html)">$(site_text support_limits)</a>
<a class="btn btn-outline-primary btn-sm" href="$(site_docs_href reliefos admin-guide/network-controller.html)">$(site_text network_guide)</a>
</div>
</div>
</section>
HTML
    site_page_end
    } > "$page"
done
