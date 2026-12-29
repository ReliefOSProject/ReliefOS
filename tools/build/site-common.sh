# shellcheck shell=sh
# Shared helpers for the ReliefOS static GitHub Pages generators.
#
# POSIX sh fixes page content at build time from real artifacts. Self-hosted
# JavaScript enhances navigation, appearance and copying. Generators source
# this file to share the same routes, language links and page structure.

# site_html_escape: HTML-escape text on stdin so it is safe to place inside an
# HTML text node or a quoted attribute. Package names, versions, filenames and
# hashes are build-controlled, but we still escape every dynamic value so the
# generators can never turn a stray character into markup (plan §26, §27).
site_html_escape() {
    sed -e 's/&/\&amp;/g' \
        -e 's/</\&lt;/g' \
        -e 's/>/\&gt;/g' \
        -e 's/"/\&quot;/g' \
        -e "s/'/\&#39;/g"
}

# site_bytes_human <size>: print a byte count as a short human string. Uses
# integer arithmetic only and always appends the unit, keeping the value
# unambiguous for a technical audience.
site_bytes_human() {
    bytes=${1:-0}
    case $bytes in ''|*[!0-9]*) bytes=0 ;; esac
    kb=$(( (bytes + 1023) / 1024 ))
    mb=$(( (bytes + 1048575) / 1048576 ))
    if [ "$bytes" -lt 1024 ]; then
        printf '%s B\n' "$bytes"
    elif [ "$mb" -lt 1024 ]; then
        printf '%s KiB\n' "$kb"
    else
        printf '%s MiB\n' "$mb"
    fi
}

# Public routes are relative to the deployment root, never the host root.
# Chinese keeps the historical paths; only human pages get language prefixes.
site_use_language() {
    case $1 in
        zh-CN) site_language_prefix= ;;
        en|ja) site_language_prefix=$1/ ;;
        *) printf 'unsupported site language: %s\n' "$1" >&2; return 1 ;;
    esac
    site_language=$1
    # All generators live in tools/build. Tests may supply the resource root.
    # shellcheck source=/dev/null
    . "${SITE_I18N_DIR:-$(dirname "$0")/../../resources/pages/i18n}/$site_language.sh"
}

site_text() { site_message "$1" | site_html_escape; }

site_page_path() (
    case "$1:$2" in
        zh-CN:*) printf '%s\n' "$2" ;;
        en:docs/index.html|ja:docs/index.html) printf 'docs/%s/index.html\n' "$1" ;;
        en:*|ja:*) printf '%s/%s\n' "$1" "$2" ;;
        *) exit 1 ;;
    esac
)

# site_relative_href <current-page> <target-from-site-root>
# Remove shared directories before adding ../, including for file:// previews.
site_relative_href() (
    site_from=${1%/*}
    [ "$site_from" != "$1" ] || site_from=
    site_target=$2
    while [ -n "$site_from" ] && [ "${site_from%%/*}" = "${site_target%%/*}" ]; do
        case $site_from in */*) site_from=${site_from#*/} ;; *) site_from= ;; esac
        site_target=${site_target#*/}
    done
    site_up=
    while [ -n "$site_from" ]; do
        site_up=../$site_up
        case $site_from in */*) site_from=${site_from#*/} ;; *) site_from= ;; esac
    done
    printf '%s%s\n' "$site_up" "$site_target"
)

site_href() { site_relative_href "$site_current_path" "$1"; }
site_ui_href() { site_href "$(site_page_path "$site_language" "$1")"; }

# Documentation puts the language after the product (or after docs for portals).
site_docs_href() (
    site_manual=${1:-}
    site_doc_prefix=docs/
    [ -z "$site_manual" ] || site_doc_prefix=$site_doc_prefix$site_manual/
    site_href "${site_doc_prefix}${site_language_prefix}${2:-index.html}"
)

site_language_name() {
    case $1 in zh-CN) printf '%s' '简体中文' ;; en) printf '%s' 'English' ;; ja) printf '%s' '日本語' ;; esac
}

site_install_assets() (
    source=$1 destination=$2
    mkdir -p "$destination"
    cp "$source/resources/pages/vendor/bootstrap/bootstrap.min.css" \
        "$source/resources/pages/vendor/bootstrap/bootstrap.min.js" \
        "$source/Documentation/_static/interface.js" \
        "$source/logo.png" "$destination/"
    cp "$source/resources/pages/vendor/bootstrap/LICENSE" "$destination/bootstrap.LICENSE.txt"
)

site_asset_href() { site_href "docs/assets/$1"; }

# site_page_begin <logical-page-without-language-prefix> <title> [portal-only]
site_page_begin() {
    site_page=$1
    site_current_path=$(site_page_path "$site_language" "$site_page")
    cat <<HEAD
<!doctype html>
<html lang="$site_language" data-bs-theme="light">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>$(printf '%s' "$2" | site_html_escape)</title>
<link rel="icon" href="$(site_asset_href logo.png)" type="image/png">
<link rel="stylesheet" href="$(site_asset_href bootstrap.min.css)">
<script src="$(site_asset_href bootstrap.min.js)" defer></script>
<script src="$(site_asset_href interface.js)"></script>
HEAD
    for site_alternate in zh-CN en ja; do
        printf '<link rel="alternate" hreflang="%s" href="%s">\n' \
            "$site_alternate" "$(site_href "$(site_page_path "$site_alternate" "$site_page")")"
    done
    site_home_href=$(site_ui_href index.html)
    if [ "${3:-false}" = true ]; then
        site_home_href=$(site_ui_href docs/index.html)
        set -- docs/index.html
    else
        set -- index.html download/index.html rpr/index.html docs/index.html
    fi
    cat <<HEAD
<link rel="alternate" hreflang="x-default" href="$(site_href "$site_page")">
</head>
<body class="bg-body-tertiary d-flex flex-column min-vh-100">
<a class="visually-hidden-focusable position-absolute top-0 start-0 z-3 btn btn-primary" href="#main-content">$(site_text skip_to_content)</a>
<header class="navbar navbar-expand-lg bg-body border-bottom">
<div class="container-xl">
<a class="navbar-brand d-inline-flex align-items-center gap-1" href="$site_home_href">
<img src="$(site_asset_href logo.png)" width="40" height="40" alt="">
<span>ReliefOS</span>
</a>
<button class="navbar-toggler" type="button" data-bs-toggle="collapse" data-bs-target="#site-navigation" aria-controls="site-navigation" aria-expanded="false" aria-label="$(site_text toggle_navigation)" hidden>
<span class="navbar-toggler-icon"></span>
</button>
<div class="navbar-collapse" id="site-navigation">
<nav class="navbar-nav me-auto mb-2 mb-lg-0" aria-label="$(site_text navigation)">
HEAD
    for site_nav do
        case $site_nav in
            index.html) site_nav_label=$(site_text home) ;;
            download/index.html) site_nav_label=$(site_text download) ;;
            rpr/index.html) site_nav_label=RPR ;;
            docs/index.html) site_nav_label=$(site_text docs) ;;
        esac
        site_nav_class=nav-link
        site_nav_current=
        if [ "$site_nav" = "$site_page" ]; then
            site_nav_class='nav-link active'
            site_nav_current=' aria-current="page"'
        fi
        printf '<a class="%s" href="%s"%s>%s</a>\n' \
            "$site_nav_class" "$(site_ui_href "$site_nav")" "$site_nav_current" "$site_nav_label"
    done
    site_language_entry=false
    case "$site_language:$site_page" in
        zh-CN:index.html|zh-CN:docs/index.html) site_language_entry=true ;;
    esac
    printf '</nav>\n<nav class="languages d-flex flex-wrap align-items-center gap-2 pb-2 pb-lg-0" aria-label="%s" data-language-entry="%s">\n' \
        "$(site_text language)" "$site_language_entry"
    for site_alternate in zh-CN en ja; do
        site_language_current=
        [ "$site_alternate" != "$site_language" ] || site_language_current=' aria-current="page"'
        printf '<a href="%s" lang="%s" hreflang="%s"%s>%s</a>\n' \
            "$(site_href "$(site_page_path "$site_alternate" "$site_page")")" \
            "$site_alternate" "$site_alternate" "$site_language_current" "$(site_language_name "$site_alternate")"
    done
    cat <<HEAD
</nav>
</div>
</div>
</header>
<main id="main-content" class="container-xl flex-grow-1 py-4 py-lg-5" tabindex="-1">
HEAD
}

site_intro() {
    printf '<div class="mb-4 mb-lg-5">\n<h1 class="display-5 fw-bold">%s</h1>\n<p class="lead text-body-secondary mb-0">%s</p>\n</div>\n' \
        "$(site_text "$1")" "$(site_text "$2")"
}

# site_page_end: close <main>, emit the shared footer and finish the document.
site_page_end() {
    cat <<FOOT
</main>
<footer class="bg-body border-top">
<div class="container-xl d-flex flex-wrap justify-content-between gap-2 py-4 small text-body-secondary">
<p class="mb-0">$(site_text footer)</p>
<a class="link-body-emphasis" href="https://github.com/ReliefOSProject/ReliefOS">GitHub</a>
</div>
</footer>
</body>
</html>
FOOT
}

# site_hash_for <sha256sums-file> <filename>: read a SHA256SUMS file and echo the
# recorded hash for <filename>, or nothing if absent. Centralised so the RPR and
# download pages all derive their displayed hashes from the same file that ships
# next to them, guaranteeing the page and the checksum agree (plan §28, §46.B).
site_hash_for() {
    [ "$#" = 2 ] || return 0
    sums=$1
    want=$2
    [ -f "$sums" ] || return 0
    awk -v w="$want" '$2==w {print $1; exit}' "$sums"
}
