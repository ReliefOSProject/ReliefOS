==================
目标与构建产物
==================

产品默认写到 ``O=out/arch-root/x86_64/release``。改用其他输出目录时，
在下载、构建、签名、装配和运行各步使用同一个 ``O``。

* ``make build`` 构建内核、GRUB、运行库和应用，发布开发用
  ``packages/arch/*.pkg.tar.zst`` 与 ``kernel-install/install.bundle.json``。
* ``make sdk`` 生成供开发使用的 ``libreliefos`` 软件包，见 :doc:`sdk`。
* ``make rpr-testing`` 用显式选定的密钥生成 ``rpr-testing/<snapshot>/``。
  快照含 Arch 包、仓库数据库、公开密钥、分离签名和完整文件校验清单。
* ``make rootfs`` 消费指定签名快照，输出
  ``arch-rootfs/reliefos-systemd-rootfs*.tar.zst``。
* ``make image-vmdk`` 消费对应桌面配置的 rootfs 归档，生成
  ``images/reliefos.raw`` 和 ``images/reliefos.vmdk``。
* ``make installer`` 从签名快照组装图形和文本安装介质，输出
  ``images/reliefos-installer.iso``。
* ``make all`` 连续构建、签名并生成磁盘镜像和安装 ISO。
* ``make pages`` 从现有签名仓库和产物装配本地站点。``make release`` 在
  核对内核 gitlink 后执行完整构建与站点组装。线上发布按 :doc:`../process/releasing` 进行。

准备密钥、快照和来宾可访问地址的方法见 :doc:`building`。
