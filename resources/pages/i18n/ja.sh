# Plain text only. Keep keys in sync with zh-CN.sh and en.sh.
site_message() {
    case $1 in
        home) printf '%s' 'ホーム' ;;
        download) printf '%s' 'ダウンロード' ;;
        docs) printf '%s' 'ドキュメント' ;;
        navigation) printf '%s' 'メインナビゲーション' ;;
        language) printf '%s' '言語' ;;
        footer) printf '%s' 'ReliefOS プロジェクト — 自由でオープンなオペレーティングシステム。' ;;
        tagline) printf '%s' '自由でオープンなオペレーティングシステム。' ;;
        latest_version) printf '%s' '最新バージョン' ;;
        version) printf '%s' 'バージョン' ;;
        latest_release) printf '%s' '最新リリース' ;;
        get_started) printf '%s' 'はじめに' ;;
        packages) printf '%s' 'パッケージ' ;;
        rpr_summary) printf '%s' 'リモートパッケージリポジトリ。' ;;
        rpr_source_commit) printf '%s' 'リポジトリ生成時の Git コミット' ;;
        rpr_source_commit_missing) printf '%s' '記録なし' ;;
        rpr_download_size) printf '%s' 'ダウンロードサイズ' ;;
        rpr_dependencies) printf '%s' '依存パッケージ' ;;
        rpr_optional_dependencies) printf '%s' '任意の依存パッケージ' ;;
        rpr_changes) printf '%s' '最近のソース変更' ;;
        rpr_no_changes) printf '%s' 'このパッケージの変更履歴は記録されていません。' ;;
        download_summary) printf '%s' 'インストール ISO とチェックサム。' ;;
        source) printf '%s' 'ソースコード' ;;
        source_summary) printf '%s' 'プロジェクトのソースリポジトリ。' ;;
        docs_summary) printf '%s' 'ソースツリーから生成したガイド。' ;;
        download_title) printf '%s' 'ReliefOS ダウンロード' ;;
        installer_iso) printf '%s' 'インストール ISO' ;;
        file) printf '%s' 'ファイル' ;;
        architecture) printf '%s' 'アーキテクチャ' ;;
        size) printf '%s' 'サイズ' ;;
        checksum_help) printf '%s' 'イメージとチェックサムファイルを同じディレクトリにダウンロードし、その中で次を実行してください：' ;;
        manuals_description) printf '%s' '各製品のソースリポジトリで個別に保守、ビルドされるマニュアルです。' ;;
        os_manual) printf '%s' 'ReliefOS システムとアプリケーションのマニュアル' ;;
        nt_manual) printf '%s' 'ReliefNT カーネルマニュアル' ;;
        *) printf 'unknown site message: %s\n' "$1" >&2; return 1 ;;
    esac
}
