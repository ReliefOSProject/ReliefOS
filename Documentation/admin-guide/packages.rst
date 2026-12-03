====================
软件包与仓库
====================

pacman 管理 Arch 官方仓库的基础系统、工具、开发库和桌面依赖，以及 ReliefOS
软件仓库（RPR）中的自研程序、运行库、paru 和内核。系统的包配置保存在
``/etc/pacman.conf``，Arch 镜像列表在 ``/etc/pacman.d/mirrorlist``。
本机已安装包数据库在 ``/var/lib/pacman/local``。

新安装默认优先使用清华大学 TUNA 镜像访问 Arch 官方仓库，Arch 地理镜像作为备用。
更新软件包不会覆盖现有镜像选择；已有系统如需切换，可把
``/usr/share/reliefos/pacman/mirrorlist`` 的清华源条目放到
``/etc/pacman.d/mirrorlist`` 的首位，然后执行完整升级。

查询和安装
==========

.. code-block:: sh

   pacman -Q
   pacman -Ss gcc
   pacman -Qo /usr/bin/ls
   sudo pacman -S gcc make
   sudo pacman -R package-name
   sudo pacman -Syu

如果需要先刷新仓库索引，应使用完整的 ``pacman -Syu``。
升级准备与启动文件故障恢复见 :doc:`system-updates`。

RPR 与签名
==========

``/etc/pacman.d/reliefos-rpr.conf`` 定义 ``[rpr]``，要求软件包和数据库均通过可信签名
验证。系统首次启动时由 ``reliefos-pacman-init.service`` 初始化信任。Arch 官方
包使用 Arch 密钥环。开发快照的指纹需由独立可信渠道核对，构建和初始化方法见
:doc:`../kbuild/building`。

RPR 页面显示生成所选快照时的 Git 短提交号，链接指向完整提交。
未记录提交的旧快照不会显示当前源码的提交号。

``libreliefos`` 同时提供共享库和应用开发头文件。
``reliefos-kernel`` 依赖一个具有特定 release 和 ABI 的内核包。
该内核包拥有 ``/usr/lib/modules/<release>/`` 下的内核与模块文件。
``reliefos-boot`` 提供 dracut 和 GRUB 更新工具、钩子及启动确认服务。

ReliefPackages 与 AUR
=====================

从桌面菜单打开 ReliefPackages，或运行 ``reliefpackages``。应用通过 libalpm
查询本地和同步数据库，通过 polkit 授权执行 pacman 的安装、删除和升级事务。
更新入口与软件包管理共用同一套数据库和事务锁。界面显示 pacman 的输出，
并报告启动钩子失败或需要人工合并的配置文件。

需要 AUR 软件时，先安装工具链并用普通用户运行 paru::

    sudo pacman -Syu --needed base-devel
    paru -S package-name

paru 由 RPR 签名发布，并随 pacman 更新。检查 AUR 包的 PKGBUILD、来源与
构建步骤。paru 在普通用户身份下运行第三方构建，只在执行实际安装事务时提权。
