==================
系统更新与启动恢复
==================

安装后的系统通过同一套 pacman 数据库和签名策略滚动更新。
要同时升级 Arch、RPR 和 AUR 软件包，请以有权运行 pacman 的普通用户执行::

    reliefos-update

该命令运行 ``paru -Syu``。不要用 ``sudo`` 启动它；AUR 软件包由普通用户构建，
paru 仅在需要执行 pacman 事务时请求授权。首次构建 AUR 软件包所需的工具见
:doc:`packages`。仅升级 Arch 和 RPR 软件包时，可执行 ``sudo pacman -Syu``，
或从桌面系统菜单打开“系统更新”。

pacman 串行执行有写入的事务。升级前确认联网、软件包与启动分区空间。
软件源和签名策略见 :doc:`packages`。如果 pacman 生成 ``.pacnew``
或 ``.pacsave``，检查事务输出和本机配置，逐项合并需要保留的变更。

安装内核与发布启动项
====================

固定名称的 ``reliefos-kernel`` 包依赖本代的确切内核包。每代内核和模块
位于独立的 ``/usr/lib/modules/<release>/`` 目录。更新前的 pacman 钩子检查
``/boot`` 的挂载、写入及剩余空间。安装后由 ``reliefos-boot-update``
使用已安装模块生成 dracut initramfs，验证文件并更新 GRUB 的启动选择。
旧版本的已安装软件包与已经确认的启动项仍可使用。

钩子失败与重试
==============

安装后的钩子在包数据库变更之后运行。若界面或 pacman 输出报告失败，
查看启动发布状态，修复失败原因后重试::

    sudo reliefos-boot-update --status /
    sudo reliefos-boot-update / /boot

可从 GRUB 高级菜单选择已保留的内核。新候选内核启动后由
``reliefos-boot-confirm.service`` 核对并确认。未确认的试启动耗尽后，
下次启动选择上次已确认的内核。该选择只涉及引导文件，根文件系统中的
用户态包保留本次事务结果。详情见 :doc:`kernel-modules`。

清理已保留的内核在独立的包事务中执行。先处理本次启动或更新错误，
再查看清理候选::

    sudo reliefos-kernel-prune --dry-run / /boot
    sudo reliefos-kernel-prune / /boot

清理命令按已安装包和已发布启动项检查保护集合。运行中的内核、当前候选及有效
启动项引用的内核受保护。
