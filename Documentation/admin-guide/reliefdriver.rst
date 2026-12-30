============
ReliefDriver
============

ReliefDriver 使用 C++17 和 FLTK 编写，通过 Linux 的 sysfs、kmod 和
systemd journal 接口查看硬件、驱动及运行状态。设备发现和驱动匹配由内核负责。
程序默认包含在 installer ISO 以及所有安装配置的软件包集中。

启动与语言
==========

从应用菜单的系统分类启动 ReliefDriver，或运行 ``reliefdriver``。
右上角可切换 English、简体中文和日本語，首次启动跟随会话语言。
控制台环境可以运行 ``reliefdriver --report > hardware.txt`` 导出报告。
也可使用 ``--language=en``、``--language=zh_CN`` 或 ``--language=ja_JP``
为本次运行选择语言。

查看设备和驱动
==============

* 设备视图按处理器、显示、网络、存储、USB、输入、音频、蓝牙、摄像头、
  电源、打印机和系统设备分类。支持名称、硬件 ID、总线、驱动和 modalias 搜索，
  按列排序，以及驱动绑定状态筛选。
* 驱动视图展示总线已注册的驱动和 ``/sys/module`` 公开的模块，
  包括已加载模块及驱动所绑定的设备数量。
* 概览展示设备身份、绑定状态、驱动、模块和 sysfs 路径。属性页展示
  硬件 ID、USB 描述字段、网卡状态、电池状态、输入信息等可用字段。
  资源页展示内核公开的 IRQ、地址资源、NUMA、PCIe 链路和 DMA 信息。
* 模块页显示版本、引用计数、依赖者和参数。模块操作菜单支持读取
  ``modinfo`` 元数据，以及通过 ``modprobe --resolve-alias`` 查找匹配模块。
* 刷新按钮重新读取清单，自动刷新每五秒检查一次。设备的多个 sysfs 别名
  合并显示，虚拟设备可单独隐藏。报告包含完整设备清单，复制详情操作
  将当前项目的信息放入桌面剪贴板。

状态含义
========

“已绑定驱动”表示设备的标准 driver 链接或 uevent DRIVER 字段公开了驱动名称。
“未绑定驱动”表示该总线公开了驱动注册目录，但设备没有绑定记录。
部分系统设备无需专用驱动即可正常工作，应结合设备类型判断。
“内核接口”表示类设备或处理器接口。“绑定信息不可用”表示当前内核的
驱动绑定接口不足以确定该设备的状态。

清单覆盖运行中内核通过 sysfs 公开的总线设备、类设备和处理器。
缺少总线目录时，概览显示具体路径。ReliefNT 当前的部分 PCI 绑定信息
和 USB 总线清单公开能力有限，相应设备和操作以实际内核接口为准。

管理员操作
==========

界面以当前用户身份运行。管理员操作使用 ``sudo -A`` 调用同一程序中的
固定管理入口，密码由独立的图形 askpass 对话框交给 sudo 验证。
普通用户需要具备系统 sudo 策略授予的权限，installer 的 root 会话直接执行。
授权取消或失败会显示系统输出。

设备操作菜单支持标准的 ``drivers_probe``、驱动 ``bind`` 和 ``unbind``，
以及 ``power/control`` 的 ``auto`` 和 ``on`` 策略。PCI 重新扫描使用
``/sys/bus/pci/rescan``。内核公开相应控制文件时，菜单才启用对应操作。
解绑后的原驱动名称在当前窗口中保留，重新绑定时可使用。

解绑可能中断关联的存储、网络或输入，执行前会确认目标设备。
操作入口核对设备标识、规范路径和设备身份，串行执行管理操作，
将不支持的控制和内核拒绝的请求作为失败显示。完成变更后自动刷新。

加载模块使用系统 ``modprobe --use-blacklist`` 配置及依赖解析。
卸载使用 ``rmmod``，由内核检查引用和使用状态。内核日志按钮通过 sudo
读取本次启动最近 400 条内核 journal 记录。原始 sysfs 属性名称、
硬件厂商提供的名称和系统命令输出保留上游内容。

验证
====

运行 ``bash tests/build/test-reliefdriver.sh`` 检查分类、四种绑定状态、
别名去重、热拔插、模块清单、参数校验、UTF-8 报告和默认软件包集。
该测试使用隔离的 sysfs 文件夹。实体机可在插拔 USB 设备前后刷新，
检查清单、设备详情、三种语言和导出报告。管理操作可先选择非系统盘、
非当前输入设备的测试硬件，确认授权、日志和绑定恢复。

参考接口
========

* `Linux sysfs <https://docs.kernel.org/filesystems/sysfs.html>`_
* `Linux 驱动绑定 <https://docs.kernel.org/driver-api/driver-model/binding.html>`_
* `PCI sysfs ABI <https://www.kernel.org/doc/Documentation/ABI/testing/sysfs-bus-pci>`_
* `运行时电源管理 <https://docs.kernel.org/power/runtime_pm.html>`_
* `sudo 手册 <https://www.sudo.ws/docs/man/sudo.man/>`_
