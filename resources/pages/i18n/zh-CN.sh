# Plain text only. site_text escapes messages at the HTML boundary.
site_message() {
    case $1 in
        home) printf '%s' '首页' ;;
        download) printf '%s' '下载' ;;
        docs) printf '%s' '文档' ;;
        navigation) printf '%s' '主导航' ;;
        language) printf '%s' '语言' ;;
        footer) printf '%s' 'ReliefOS 项目 — 自由开放的操作系统。' ;;
        tagline) printf '%s' '自由开放的操作系统。' ;;
        latest_version) printf '%s' '最新版本' ;;
        version) printf '%s' '版本' ;;
        latest_release) printf '%s' '最新发行版' ;;
        get_started) printf '%s' '开始使用' ;;
        packages) printf '%s' '软件包' ;;
        rpr_summary) printf '%s' '远程软件包仓库。' ;;
        rpr_source_commit) printf '%s' '仓库生成时的 Git 提交' ;;
        rpr_source_commit_missing) printf '%s' '未记录' ;;
        rpr_download_size) printf '%s' '下载大小' ;;
        rpr_dependencies) printf '%s' '依赖' ;;
        rpr_optional_dependencies) printf '%s' '可选依赖' ;;
        rpr_changes) printf '%s' '近期更新日志' ;;
        rpr_no_changes) printf '%s' '暂无此软件包的源码变更记录。' ;;
        download_summary) printf '%s' '安装 ISO 镜像及校验和。' ;;
        source) printf '%s' '源码' ;;
        source_summary) printf '%s' '项目源码仓库。' ;;
        docs_summary) printf '%s' '从源码树构建的使用指南。' ;;
        download_title) printf '%s' 'ReliefOS 下载' ;;
        installer_iso) printf '%s' '安装 ISO 镜像' ;;
        file) printf '%s' '文件' ;;
        architecture) printf '%s' '架构' ;;
        size) printf '%s' '大小' ;;
        checksum_help) printf '%s' '将镜像和校验和文件下载到同一目录后，在该目录执行：' ;;
        manuals_description) printf '%s' '两套独立手册分别在各产品的源码仓库中维护和构建。' ;;
        os_manual) printf '%s' 'ReliefOS 系统与应用手册' ;;
        nt_manual) printf '%s' 'ReliefNT 内核手册' ;;
        *) printf 'unknown site message: %s\n' "$1" >&2; return 1 ;;
    esac
}
