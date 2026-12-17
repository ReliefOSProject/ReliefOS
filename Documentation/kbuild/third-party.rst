==================
第三方来源与归属
==================

隔离的 Arch 构建根在 ``tools/build/arch-root.Dockerfile`` 固定官方基础
镜像摘要。工具链和系统依赖由 pacman 从签名的 Arch 仓库安装。
第一次准备工具链时使用当前镜像站索引。同一配方复用本地构建镜像。

ReliefNT 及直接导入的应用源码使用 Git 记录的提交。GRUB 来自
``configs/grub.lock.json`` 记录的上游归档，构建前校验 SHA-256，并应用
配套补丁。``configs/application-sources.lock.json`` 与各 PKGBUILD
记录其余直接构建的应用源码，例如 st、paru 和 Nuked OPL3。
paru 的 Rust 依赖由其固定上游提交中的 ``Cargo.lock`` 确定。

``reliefos-ntfs`` 从同一源码锁获取 SlateNTFS，校验归档并应用
``patches/slate-ntfs/`` 中的补丁。``make fetch`` 根据
``userland/fs/ntfs/core/Cargo.lock`` 准备 Cargo 依赖，Arch 打包在离线
构建容器中通过 ``glibc-ntfs`` 构建 FUSE daemon。

获取或更新依赖使用 ``make fetch``。常规 ``make build`` 在无网络的
构建容器内消费已准备好的输入。打包依赖和软件包归属由 Arch PKGBUILD
声明，来宾从官方仓库和签名 RPR 安装。

向本仓引入或更新第三方源码时，同步维护来源、完整性信息和许可证。
``NOTICE`` 记录项目直接再分发的来源，归档的第三方文本保留上游措辞。
