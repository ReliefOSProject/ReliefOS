==========
配置与版本
==========

输出与配置
==========

产品默认使用 ``O=out/arch-root/x86_64/release``，原生 Kbuild 测试
默认使用 ``O=out/x86_64/release``。可通过 ``PROFILE=debug``
选择调试构建。每个输出目录拥有独立配置和构建锁。

``ARCH_DESKTOP=icewm|xfce|console`` 选择装配配置。IceWM 是默认桌面，
Xfce 为实验选项，控制台模式进入 ``multi-user.target``。
自有应用与配置来自 Arch 包，包清单在
``tools/build/arch-applications.list`` 和
``tools/build/arch-guest-packages.sh``。安装时可以另选桌面。

内核菜单和默认配置由 ReliefNT 维护。进入 ``make kernel-menuconfig``
选择需要的设备与可加载模块，使用 ``make kernel-olddefconfig`` 将已有配置
同步到新源码。重新设置默认值用 ``make defconfig``。
内核构建树默认位于选定输出目录的 ``reliefnt/``，可通过 ``RELIEFNT_O`` 指定。

版本身份
========

主仓和内核各自使用 ``configs/build-version``。ReliefOS 版本与
安装后 ``/etc/os-release`` 的 ``VERSION_ID`` 一致。内核包含发布版本、
后缀和构建输入标识，可用 ``uname -r`` 查看。

改变内核后缀可传入 ``EXTRAVERSION`` 与 ``LOCALVERSION``。
``SOURCE_DATE_EPOCH`` 默认取当前提交时间，固定输入与时间产生一致的构建身份。
更新包序号默认为主仓提交的第一父提交链长度；浅克隆发布时通过
``RELIEFOS_KERNEL_PACKAGE_SEQUENCE`` 提供递增序号。软件包和引导归属
规则见 :doc:`building`。
