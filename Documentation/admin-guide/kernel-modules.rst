==================
内核模块的系统管理
==================

ReliefNT 的可加载模块采用 Linux 风格的 Kconfig、Kbuild、ELF ``.ko`` 和
模块管理命令。模块必须针对正在使用的 ReliefNT 内核重新编译；这不表示
Linux 原版二进制模块或其全部内核内部 API 可直接使用。POSIX 不定义
内核模块格式，用户态系统调用遵循已实现的 Linux x86_64 ABI。

构建配置
========

从 ReliefOS 根目录执行::

    mkdir -p out/tmp
    export TMPDIR="$PWD/out/tmp"
    make O=out/modules defconfig
    make O=out/modules kernel-menuconfig
    make O=out/modules fetch
    make O=out/modules -j8 build

``defconfig`` 明确重置 OS 和对应内核的配置，默认生产组件均为内置 ``y``。
在内核菜单中可将有独立生命周期的部件改为 ``m``；调度、内存、模块加载器
和 VFS 等启动核心保持内置。``kernel-allmodconfig`` 将可模块化部件选为 m；
``kernel-olddefconfig`` 同步已有内核配置。普通构建不会把 m 偷改回 y。
关闭 ``CONFIG_MODULES`` 时仍可生成全内置系统。

模块与 initramfs 消费内核实际 install manifest。镜像打包检查根控制器、
根文件系统及其依赖闭包，拒绝缺失必需功能、模块错 ABI 或成对载荷不一致，
不会为让构建成功而静默修改配置。产物位置沿用 :doc:`../kbuild/building`。

启动与自动加载
==============

GRUB 使用 Multiboot2 加载内核和 dracut 生成的 CPIO initramfs。
生成工具根据内核配置优先选择 Zstandard，其次选择 gzip，兼容旧内核的原始 CPIO。
常规启动优先挂载指定 PARTUUID 的 ext4 根。需要模块才能访问根设备时，
dracut 通过 kmod 加载模块并切换到真实根。进入系统后，
``systemd-modules-load.service`` 读取当前 release 的平台模块清单，
udev 根据 PCI 设备的 sysfs modalias 自动加载匹配模块。

管理员可使用 ``/etc/modules-load.d/*.conf`` 和 ``/etc/modprobe.d/*.conf``。
同名配置的覆盖、屏蔽、blacklist 和参数由实际模块工具与加载策略处理。
不要把旧内核版本的生成平台清单复制成所有版本共享的静态配置。

查询与装卸
==========

在目标 ReliefOS 系统内执行::

    uname -r
    lsmod
    modinfo module_name
    sudo modprobe module_name
    sudo modprobe -r module_name

模块安装在 ``/usr/lib/modules/<uname -r>/``。modprobe 读取目标兼容 depmod
生成的依赖、别名和内置数据库；内置模块的 modprobe 是有效的空操作。
修改内核模块需要内核检查的 ``CAP_SYS_MODULE``，仅在 UI 中获得管理员
身份不能绕过该检查。错误版本、未解析符号和损坏 ELF 必须明确失败。

活跃挂载、打开的设备、用户映射、IRQ、DMA 和在途回调会保留模块 owner。
卸载忙碌的根磁盘、文件系统、DRM 或 PCM 实现被拒绝属于正常行为。
不能为了让卸载命令返回成功而释放仍在使用的代码。

更新与恢复
==========

签名内核包及 RPR 的完整事务见 :doc:`packages`。A/B 选择记录绑定完整
模块 ABI、内核 SHA-256 和 initramfs SHA-256；版本目录还包含成对清单。
首次安装的残缺零分配或同一候选版本记录可重试，不明旧记录不会被覆盖。

更新后的候选内核只有一次自动试启动机会。选择器在真正启动菜单项时，先
通过上游 GRUB ``save_env`` 在预分配的状态文件中消耗这次机会；写入失败
会拒绝候选内核并保留已确认版本。候选启动后，systemd 的
``reliefos-boot-confirm`` 服务调用引导核对工具，核对运行内核、启动参数中的
A/B 槽位、发布代数和 initramfs 摘要，以及完整的已安装载荷，才确认本次启动。
同一 ``uname -r`` 下不同 initramfs 不能互相代为确认。
确认期间持有 POSIX 更新锁，每份 ESP 内核及 initramfs 只读取并校验一次，
随后依据有效槽位的发布代数判定最新版本。

确认工具也可从根文件系统的
``/.reliefos/kernel-bundles/<release>/<initramfs-sha256>`` 读取完整载荷，
并按运行版本和启动参数中的 initramfs 摘要选择目录。载荷必须通过完整性校验，
且其内核、模块 ABI 与启动记录一致。可使用 ``reliefos-mkbundle --persist`` 生成持久
载荷。pacman 的更新钩子使用这一持久载荷。

若候选内核 panic、被复位或在确认前中断，下次启动自动选择保留的已确认槽位。
此机制不主动复位已挂起的机器，也不回滚用户态 pacman 事务；它只在下一次启动时回退
内核及 initramfs。达到 multi-user.target 的核心服务启动顺序是确认边界，不代表所有
桌面应用、网络服务或外设都经过健康检查。再次发布不同候选版本时，原生发布器
会覆盖未确认槽位，继续保留最后一个已确认版本。相同候选的重试发布是幂等的，
不会暗中重置已经消耗的试启动次数。

查看当前记录可执行::

    /usr/libexec/reliefos/kernel-bundle --boot-status / /boot

Arch/systemd 系统由 ``reliefos-boot`` 包提供并在根文件系统装配时启用
``reliefos-boot-confirm.service``。该服务在 ``multi-user.target`` 完成后运行，
等待 ``/boot`` 挂载，并要求它是独立挂载点。确认命令失败时服务进入失败状态，
候选版本保持未确认。管理员可以在修复启动分区问题后重新启动该服务。

健康记录绑定到不可变选择记录的发布代数。缺失、损坏或旧代数的健康记录
不会被当作启动成功。日常包更新保留正在使用的 BIOS/EFI 加载器。

故障模型包括任一步写入/同步失败、未同步数据或目录条目丢失，以及非当前
选择记录撕裂。同步成功的数据被设备丢弃、任意 FAT 元数据损坏，以及更新
MBR/EFI 固件加载器本体，超出日常内核包 A/B 发布的保证范围。
QEMU、VMware 和真实硬件的运行证据分别记录，不能互相替代。

固件选择器的回归测试使用独立、无可执行内核的 ISO，在真实 BIOS 和 UEFI
GRUB 中检查摘要参数、成对载荷和回退选择::

    TMPDIR="$PWD/out/tmp" python3 tools/test_kernel_slots_qemu.py \
        --stage out/arch-root/x86_64/release --output out/grub-slot-check

先对同一输出运行 ``make build``，输出目录必须尚不存在。
GRUB 的本地补丁为上游 ``hashsum`` 增加单文件 ``--expected`` 比对；选择器
独立验证内核和 initramfs 的实际字节，避免把缺项校验清单当作载荷验证。
升级内核包不替换固件加载器；更新此选择器时，必须同时安装同版 BIOS/EFI
GRUB 模块，不能仅复制新的配置文件到旧版 GRUB。

实际 GRUB 的健康记录写入与下次启动回退使用独立可写 FAT 磁盘验证::

    TMPDIR="$PWD/out/tmp" python3 tools/test_boot_health_qemu.py \
        --grub-host out/ci-native/grub-host \
        --grub-efi out/ci-native/grub-efi/lib/grub/x86_64-efi \
        --output out/grub-health-check

该测试分别运行 BIOS 和 UEFI，覆盖试启动消耗、未确认回退、确认后选择新版本、
过期记录回退和模拟写入错误；使用不可执行载荷，不冒充真实内核启动证据。

内核内部机制、模块开发和构建 SDK 由 ReliefNT 手册持有；本页只说明
ReliefOS 配置、包管理及启动策略。
