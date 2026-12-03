# Plain text only. Keep keys in sync with zh-CN.sh and ja.sh.
site_message() {
    case $1 in
        home) printf '%s' 'Home' ;;
        download) printf '%s' 'Download' ;;
        docs) printf '%s' 'Docs' ;;
        navigation) printf '%s' 'Main navigation' ;;
        language) printf '%s' 'Language' ;;
        footer) printf '%s' 'ReliefOS Project — a free and open operating system.' ;;
        tagline) printf '%s' 'A free and open operating system.' ;;
        latest_version) printf '%s' 'Latest version' ;;
        version) printf '%s' 'Version' ;;
        latest_release) printf '%s' 'Latest release' ;;
        get_started) printf '%s' 'Get started' ;;
        packages) printf '%s' 'Packages' ;;
        rpr_summary) printf '%s' 'The Remote Package Repository.' ;;
        rpr_source_commit) printf '%s' 'Git commit at repository generation' ;;
        rpr_source_commit_missing) printf '%s' 'Not recorded' ;;
        rpr_download_size) printf '%s' 'Download size' ;;
        rpr_dependencies) printf '%s' 'Dependencies' ;;
        rpr_optional_dependencies) printf '%s' 'Optional dependencies' ;;
        rpr_changes) printf '%s' 'Recent source changes' ;;
        rpr_no_changes) printf '%s' 'No source changes recorded for this package.' ;;
        download_summary) printf '%s' 'Installer ISO with checksums.' ;;
        source) printf '%s' 'Source' ;;
        source_summary) printf '%s' 'Project source repository.' ;;
        docs_summary) printf '%s' 'Guides generated from the source tree.' ;;
        download_title) printf '%s' 'ReliefOS Download' ;;
        installer_iso) printf '%s' 'Installer ISO' ;;
        file) printf '%s' 'File' ;;
        architecture) printf '%s' 'Architecture' ;;
        size) printf '%s' 'Size' ;;
        checksum_help) printf '%s' 'Download the image and checksum file into the same directory, then run there:' ;;
        manuals_description) printf '%s' "Separate manuals, maintained and built from each product's own source repository." ;;
        os_manual) printf '%s' 'ReliefOS system and application manuals' ;;
        nt_manual) printf '%s' 'ReliefNT kernel manuals' ;;
        *) printf 'unknown site message: %s\n' "$1" >&2; return 1 ;;
    esac
}
