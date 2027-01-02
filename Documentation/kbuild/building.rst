==========
从源码构建
==========

宿主与隔离构建根
================

在 x86_64 Linux 上可以通过本地 Docker 构建，无需在宿主安装 pacman、Arch 包或
编译器。宿主需要 Bash、Git 2.31+、GNU Make 4.3+、coreutils、awk、sed 和
util-linux（``flock``），以及可通过 Unix socket 访问的 Docker Engine 25+。
例如 Debian 13 可安装 ``docker.io git make``；先按宿主发行版的说明配置
Docker。以普通用户执行，不要使用 ``sudo make``。Docker daemon 对其使用者授予高权限，
仅使用受信任的本地 daemon；目前不支持远端、rootless 或 userns-remap 模式。
源码和 ``O`` 路径沿用 Kbuild 的字符限制，不支持空格。

在仓库根目录依次运行::

    git submodule update --init --recursive
    make doctor
    make fetch
    make build ARCH_JOBS=8

``doctor`` 只检查宿主条件，不下载、不创建输出；``make -n`` 可预览入口。
``fetch`` 使用摘要固定的官方 Arch 基础镜像和 pacman 签名验证准备工具链，
并下载校验 ReliefNT、paru 和 st 锁定的源码与依赖。Arch 软件仓库滚动更新；固定的是基础镜像，
不是每次初次获取时的软件仓库快照。

``make fetch`` 默认从官方 Docker Hub（``docker.io``）拉取 Arch 基础镜像。
如需使用 1ms 镜像站，将上面的 ``make fetch`` 替换为::

    make fetch ARCH_BASE_REGISTRY=docker.1ms.run

该参数只影响基础镜像的下载地址，两种来源使用相同的镜像摘要和软件包验签设置。
如果本地已有同一构建配方生成的镜像，``make fetch`` 会直接复用，不会重新拉取基础镜像。

``build`` 不拉镜像、不联网，先运行根 Makefile 的 ``kernel`` 目标，
再用 ``makepkg`` 构建 glibc 版 ``libreliefos``、``paru``、``reliefos-filesystem``、
``reliefos-st``、``reliefos-desktop``、应用包和版本化内核包。
容器内使用调用者的 UID/GID，
源码、Git 元数据和容器根均为只读；下载缓存保存在 ``O/downloads/``。
默认 ``O=out/arch-root/x86_64/release``，也可为这三个命令指定同一个新目录。
隔离构建和原生 Kbuild 使用各自的 ``O``。

``SOURCE_DATE_EPOCH`` 默认取 ReliefOS 提交时间，用于用户态和镜像。
内核编译、头文件导出及实体包使用独立的 ``KERNEL_SOURCE_DATE_EPOCH``，默认取
ReliefNT 提交时间，也可显式指定。只修改网页、安装器或其他用户态代码不会再改变
内核身份；内核源码、配置、工具链或内核时间变化仍会产生新的内核 release。
固定名称的 ``reliefos-kernel`` 更新包继续使用主仓递增序号，指向对应的实体包。

已有完整构建输出时，可运行 ``make O=/path/to/output arch-kernel``，仅增量编译
内核、打包工具及版本化内核和更新包。此入口沿用隔离构建根，并在离线环境中运行。
发布新一代内核时使用递增的 ``RELIEFOS_KERNEL_PACKAGE_SEQUENCE``，随后运行
``make O=/path/to/output rpr-testing`` 签名。其他软件包沿用现有构建输出中的版本和内容。
CI 的签名内核升级检查使用同一入口生成候选内核。

输出包括 ``O/generated/system/rntImage``、``kernel.debug``、
``O/kernel-install/install.bundle.json`` 和
``O/packages/arch/`` 下的 Arch 包。构建检查运行库的 merged-usr 路径、ELF 依赖和
使用包内头文件与库的程序，也检查 paru 的 libalpm 依赖并执行包内程序。开发包在下一阶段签名，再用于装配系统。

内核包的开发工具可通过 ``O/host/bin/reliefos-kernel-tools arch-kernel-stage
INSTALL OUTPUT`` 生成 merged-usr 暂存树，输出路径须为绝对路径。工具验证
``INSTALL/install.bundle.json`` 及其全部成员，按当前 release 将内核、调试信息和模块
放入 ``OUTPUT/usr/lib/modules/<release>/``，并生成 ``arch-kernel-stage.json`` 校验清单。
未指定索引工具时，输出只包含安装清单列出的文件。校验或复制失败时保留上一次发布的暂存树。

在命令末尾依次指定原生 kmod 的 ``MODINFO DEPMOD`` 路径，可验证模块名称、ABI、
加载策略和依赖关系，并生成 ``modules.dep``、``modules.alias``、``modules.symbols``
及其二进制索引。平台加载清单位于该 release 目录的
``modules-load.d/reliefnt-platform.conf``，清单和索引均计入校验清单。索引生成失败时
保留上一次发布的暂存树。``build`` 在隔离构建根中使用此模式。

``reliefos-boot`` 安装官方 ``systemd-modules-load.service`` 的 drop-in，在标准扫描前
通过 ``%v`` 读取运行内核的 release，将对应平台清单链接到
``/run/modules-load.d/reliefnt-platform.conf``。升级后回退旧内核时仍使用旧版清单。
清单缺失或为空时可继续标准扫描。同名配置在 ``/etc/modules-load.d``、
``/run/modules-load.d``、``/usr/local/lib/modules-load.d`` 或 ``/usr/lib/modules-load.d``
中存在时优先，包含 ``/dev/null`` 屏蔽链接。准备步骤支持重复执行，失败会使服务报告失败。

``build`` 将经过验证的内核文件打包到 ``/usr/lib/modules/<release>/``，包名包含
release 和完整模块 ABI。不同身份的内核包可并存。包文件保存在 ``O/packages/arch/``，
``reliefos-kernel-current`` 依次记录版本化内核包和固定名称 ``reliefos-kernel`` 更新包的
文件名。更新包精确依赖本次构建的内核包，升级时已安装的旧内核包保留。默认更新包版本
为 ``1.<sequence>-1``，序号取 ReliefOS 提交的第一父提交链长度；浅克隆须通过
``RELIEFOS_KERNEL_PACKAGE_SEQUENCE`` 指定正整数序号。序号须随发布递增，同一包身份
已有不同内容时构建失败。

``reliefos-kernel`` 安装 ``/usr/lib/reliefos/kernel/current-release``，其中记录
该更新包所依赖内核的 release，供启动载荷生成使用。升级更新包会替换此记录，
已安装的版本化内核包继续保留。

``build`` 还构建 ``reliefos-boot``，并以 ``reliefos-boot-current`` 记录当前包名。
该包的版本使用上述构建序号，testing RPR 签名发布后由 pacman 安装和更新。发布时拒绝
相同版本不同内容或低于当前快照的版本。根文件系统装配会安装该包并验证一次真实的
initramfs 生成，临时验证产物不进入归档。

``libreliefos`` 包的发行号使用 ``1.<sequence>``，``libreliefos-current`` 记录当前包名。
``reliefos-boot`` 中的 ``/usr/libexec/reliefos/kernel-bundle`` 使用 glibc，并声明本次
构建运行库的最低版本依赖。发布 testing RPR 时检查包架构和运行库依赖，拒绝运行库
版本回退或同一版本的不同内容。

安装系统后，可运行 ``reliefos-mkinitramfs /usr/lib/modules/<release> /boot/initramfs-<release>.img``
为指定内核生成通用 initramfs，并按其配置选择 Zstandard、gzip 或原始 CPIO。
命令核对内核包的文件归属、完整性和 initramfs 配置，使用该 release 的配置和模块目录
调用 dracut，并检查归档和 ``init``。成功时在目标目录原子替换输出，失败时保留原有文件。

dracut 对支持文件名填充的内核启用增强 CPIO。重建早期内核的启动归档时使用普通 CPIO。

未显式设置 ``TMPDIR`` 且 ``/run`` 为至少剩余 128 MiB 的 tmpfs 时，
dracut 在该内存文件系统中暂存目录树。最终归档仍写入目标文件系统，
归档内容和原子发布规则不变；其他情况沿用 dracut 的暂存目录设置。

运行 ``reliefos-mkbundle /usr/lib/modules/<release> /path/to/new-bundle`` 可从已安装的
版本化内核包生成经过校验的启动载荷。命令核验 pacman 的文件归属和完整性，并以包所
拥有的模块文件副本运行 dracut，再生成校验清单和初始启动记录。载荷目录必须尚不存在，
生成失败保留原有目标。构建后的载荷可由 ``reliefos-kernel-bundle --inspect`` 检查。

运行 ``reliefos-mkbundle --persist /usr/lib/modules/<release> /`` 可将完整载荷保存到
根文件系统的 ``/.reliefos/kernel-bundles/<release>/<initramfs-sha256>``。载荷目录
必须位于根文件系统，存储路径不得包含符号链接。并发发布通过锁协调，重复生成会校验并
复用一致载荷，内容冲突或生成失败时保留已有载荷。pacman 更新钩子通过
``reliefos-boot-update`` 调用该入口。

在命令开头添加 ``--print-path`` 时，标准输出仅包含生成的载荷绝对路径，生成日志写入
标准错误，便于后续启动事务使用该路径。

``reliefos-boot-update / /boot`` 读取已安装的内核 release，检查独立挂载的启动分区，
生成持久载荷并按待发布文件检查可用空间，然后启用启动确认服务并发布双槽候选。
事务通过锁串行执行，已有一致的启动文件可用于重试。执行阶段和失败退出码保存在
``/var/lib/reliefos/boot-update/status``，可用 ``reliefos-boot-update --status /`` 查询。
修复失败原因后可再次运行更新命令。pacman 或 paru 安装、升级 ``reliefos-kernel``
后会自动运行该事务。钩子失败时 pacman 可能仍返回成功，须检查上述状态。

旧内核通过独立事务清理。先执行 ``reliefos-kernel-prune --dry-run / /boot``
查看候选包，再执行 ``reliefos-kernel-prune / /boot`` 确认删除。
``--noconfirm`` 可用于已经确认候选的自动化流程。命令保护运行内核、已安装更新包
所指的内核、最后确认启动的版本，以及全部有效启动槽引用的版本和完整模块 ABI。
缺少可信确认记录或保护版本的包归属不完整时，清理失败。

清理与启动发布使用同一把锁，并在 pacman 持有数据库锁的 PreTransaction 阶段再次
核对保护集合。额外的临时钩子保留系统及管理员配置的正常钩子，结束后删除。
删除以版本化包的完整文件清单为范围，保留其他模块、持久启动载荷及 ESP 启动文件。
遇到数据库锁或中途失败后可重试，升级钩子只负责生成和发布启动文件。

pacman 安装钩子可以重新生成模块索引。载荷使用包拥有的模块副本重新生成索引，
因此本机额外安装的模块不会进入载荷。

已有内核载荷校验器和双槽发布器支持清单使用 ``lib/modules/<release>/`` 或
``usr/lib/modules/<release>/``，同一清单不能混用两种路径。校验按清单中的实际路径
访问文件，merged-usr 系统可保留 ``/lib`` 指向 ``usr/lib`` 的符号链接。

启动事务可调用 ``reliefos-boot-preflight /boot <required-bytes>`` 检查启动目录本身是否
为挂载点、挂载是否可写及可用空间是否满足给定的字节数。调用方负责计算事务所需空间。
检查使用临时文件验证实际写入，失败时保留已有启动文件。

签名 testing RPR
----------------

运行 ``make build`` 后，用同一个 ``O`` 生成 testing pacman 仓库。宿主需要
``gpg`` 和 ``gpgv``。使用源码树和输出目录之外、由当前用户持有的 0700 GnuPG
目录，以及预先选定的签名主密钥完整指纹::

    RPR_GNUPGHOME=/path/to/signing-home RPR_SIGNING_FINGERPRINT='YOUR_FULL_FINGERPRINT' make rpr-testing

签名在宿主完成，私钥不进入构建容器。命令将包、数据库、分离签名、公开密钥和
校验和写到 ``O/rpr-testing/<snapshot>/``；签名验证通过后才发布完整的本地快照，
本地构建不会上传快照。上线时先完整上传快照，再切换客户端
使用的 URL，不能逐件覆盖正在服务的快照。

testing RPR 收录当前版本化内核包、固定名称的更新包，以及 ``reliefos-desktop``、
``reliefos-st`` 等本地构建包。每个签名主密钥在同一个 ``O`` 下通过
``rpr-testing/current-<完整大写指纹>`` 维护本地快照历史。签名的 ``kernel-history``
按发布顺序记录当前内核和最多一个不同的回退内核；重复发布相同内核不会增加数量。
从旧快照迁移时优先保留上一更新包实际指向的内核，缺少顺序记录时才按包构建时间
选取一个回退版本。更新包版本不得回退，同一更新包版本和同一内核身份的内容必须一致。
发布失败时保留原历史指针。更换 ``O`` 或签名主密钥会开始新的本地历史，除非迁移已有历史。

Pages 额外保留上一快照仍引用的内核下载链接一个发布周期，因此在线目录通常最多包含
三个实体内核包，仓库数据库最多收录两个。更早的实体包不再由滚动仓库提供，
已安装内核和本机回退启动文件不受影响。首次采用此策略会清除旧仓库长期累积的实体包；
旧缓存索引失效时先执行 ``pacman -Syu``，再安装仓库中的包。

客户端必须先通过独立可信渠道取得发布者的完整指纹。在 Arch 测试环境中，可用
``bash tools/build/arch-rpr-trust.sh PUBLIC_KEY FINGERPRINT PACMAN_GPGDIR`` 初始化一个
新的 pacman 信任目录。已签名的 ``reliefos-keyring`` 包保存公开信任数据，
不能替代首次指纹核验。让 ``[rpr]`` 指向所选快照，仓库使用
``SigLevel = Required TrustedOnly``；testing 环境之外使用 HTTPS。此入口不配置
系统 pacman，也不安装或切换系统组件。

``reliefos-filesystem`` 依赖官方 Arch ``filesystem`` 和 ``systemd``，提供系统标识及
普通物理有线接口的默认配置。``/etc/os-release`` 通过相对符号链接指向
``/usr/lib/reliefos/os-release``。有效标识为 ``ID=reliefos``、``ID_LIKE=arch``，
``VERSION_ID`` 与 ReliefOS 版本一致。Arch ``filesystem`` 保持 merged-usr 布局、
``/usr/lib/os-release`` 和 ``/etc/resolv.conf`` 的包归属。

paru 从上游固定提交构建，依赖使用上游 ``Cargo.lock``；不从 AUR 获取 paru 的构建脚本
或二进制。通过 testing RPR 安装 ``paru``，之后用 ``pacman -Syu`` 同其他系统包一起更新。
升级时保留修改过的 ``/etc/paru.conf``。运行 paru 和构建 AUR 包应使用普通用户，
准备好 ``base-devel``，仅为实际的 pacman 安装事务授权。RPR 的签名不为 AUR 内容背书；
运行第三方构建脚本之前仍需审查其源码和构建指令。

装配 Arch/systemd 根文件系统
-----------------------------

用同一个 ``O`` 下已签名的 testing 快照和独立核验的签名主密钥指纹运行::

    RPR_SNAPSHOT=/path/to/output/rpr-testing/SNAPSHOT_ID RPR_SIGNING_FINGERPRINT='YOUR_FULL_FINGERPRINT' RPR_SERVER_URL=https://testing.example.org/rpr make O=/path/to/output rootfs

开发用 ``rootfs`` 显式联网，在独立的 Arch 容器中从空包数据库安装官方 ``base``、
systemd、D-Bus broker、dracut 和 testing RPR 的 ReliefOS 包，包括 ``reliefos-kernel``
及其精确依赖的版本化内核包。官方安装钩子在容器内运行，任一事务或钩子失败都会阻止发布。

``ARCH_DESKTOP`` 选择开发根文件系统的桌面配置，输出均保存在 ``O/arch-rootfs/``。
在上述命令末尾添加 ``ARCH_DESKTOP=xfce`` 或 ``ARCH_DESKTOP=console`` 可选择对应配置。

* ``icewm`` 为默认值，安装 ``reliefos-desktop``、``reliefos-st`` 及官方 Ly、Xorg、IceWM 依赖，
  输出 ``reliefos-systemd-rootfs.tar.zst``。
* ``xfce`` 为实验选项，另装官方 Xfce 会话、窗口管理器、面板、桌面和 Thunar 等包，
  输出 ``reliefos-systemd-rootfs-xfce.tar.zst``。
* ``console`` 使用 ``multi-user.target``，输出 ``reliefos-systemd-rootfs-console.tar.zst``。

图形配置通过 ``graphical.target`` 启动官方 ``ly@tty1.service``，使用 Arch 包随附的 PAM 配置。
ReliefOS 的 Ly 配置、会话选择和 IceWM 自启动规则见 :doc:`../admin-guide/desktop`。
三种配置均用 glibc ``locale-gen`` 生成 en_US、zh_CN 和 ja_JP 的 UTF-8 区域数据，
初始 ``/etc/locale.conf`` 为 ``LANG=en_US.UTF-8``，详见 :doc:`../userspace-api/locale`。

归档排除安装时的挂载、缓存、已初始化的机器 ID 和临时 pacman 信任目录。
已校验的持久内核载荷进入归档，供离线磁盘装配和安装后的启动更新使用。
载荷发布锁文件在归档前删除。

默认在线仓库为 ``https://reliefosproject.github.io/ReliefOS/rpr``，镜像使用内置的正式 RPR 公钥。
开发测试可用 ``RPR_SERVER_URL`` 指定其他仓库，并使用所选快照的签名公钥。目标系统的
``/etc/pacman.d/reliefos-rpr.conf`` 将该地址配置为 ``[rpr]``，包和数据库均须通过
可信签名验证。首次启动时 ``reliefos-pacman-init.service`` 使用已安装的 Arch 和
ReliefOS 公钥初始化独立的 pacman 信任目录，后续密钥包升级会更新 ReliefOS 信任数据。

组装时离线启用官方 ``systemd-networkd.service`` 和 ``systemd-resolved.service``。
``/etc/resolv.conf`` 链接到 ``/run/systemd/resolve/stub-resolv.conf``，运行时由 resolved
提供本地 DNS stub。官方 networkd 启用规则同时带入关联 socket、generator 和 wait-online。

包内 ``/usr/lib/systemd/network/89-reliefos-wired.network`` 使用 ``Kind=!*`` 和
``Type=ether`` 匹配普通物理有线接口，设置 ``DHCP=yes`` 和 ``IPv6AcceptRA=yes``，
由 networkd 获取 DHCP 配置并接受 IPv6 路由通告。管理员可在
``/etc/systemd/network/89-reliefos-wired.network`` 提供同名覆盖配置。

仅验证 filesystem 包时，可使用已有 Arch 构建镜像运行轻量入口。

.. code-block:: sh

    mkdir -p out/network-defaults-check
    ARCH_TEST_IMAGE=reliefos-arch-build:EXISTING_TAG bash tests/integration/arch-rpr-testing.sh out/network-defaults-check --filesystem-only

该入口离线构建实际包，检查网络配置、依赖、同输出目录的旧包清理及失败回滚。
完整 ``--with-rootfs`` 验证还检查服务启用链接与 resolver 链接。轻量入口仅使用已有镜像。
filesystem 新归档通过原子重命名发布后，清理该包的旧归档及签名。打包或重命名失败时保留旧产物。

桌面和会话设置见 :doc:`../admin-guide/desktop`。

装配 Arch BIOS/UEFI 磁盘
------------------------

完成同一 ``O`` 的 ``build``、签名 testing RPR 和 ``rootfs`` 后运行::

    make O=out/arch-root/verify image-vmdk

该入口在离线 Arch 容器内将 rootfs 解包到私有目录，保留数字 UID/GID、权限、ACL、
扩展属性和包文件时间。装配前核对唯一持久内核载荷的 release 与 SHA256 清单，
复用产品的 GRUB BIOS/UEFI 和磁盘布局入口，输出 ``O/images/reliefos.raw`` 与
``O/images/reliefos.vmdk``。根分区为 ext4，ESP 挂载到 ``/boot``，两者通过 PARTUUID
写入 fstab。根分区预留后续内核更新及下载空间。

Arch rootfs 构建和离线安装都检查本次 pacman
事务是否已生成动态链接器缓存、系统用户、日志目录和硬件数据库。仅当所需钩子、生成文件和本地 hwdb 检查全部通过时，才调用官方
``systemd-update-done`` 写入更新标记。证据不足时保留正常首启处理，之后的更新仍可触发对应服务。

``fetch`` 下载并校验锁定的 GRUB 源码；``build`` 在隔离构建根中通过
根 Makefile 编译 BIOS/UEFI GRUB，应用项目维护的原始磁盘嵌入及显式摘要校验补丁。

``ARCH_DESKTOP=xfce`` 或 ``ARCH_DESKTOP=console`` 选择同名 rootfs 归档，默认使用 IceWM。
此步骤需要预先准备好的构建镜像与归档，源码树和归档只读挂载，临时解包树在结束后删除。

Arch 镜像和离线安装写入的 GRUB 默认项优先用内置存储驱动挂载指定 PARTUUID 的 ext4 根，
由 systemd 按 fstab 挂载 ESP 和实例目录。GRUB 仍校验并加载备用 initramfs。
内核无法挂载指定根时继续使用 dracut。默认启动在屏幕和串口显示内核启动日志及 systemd
启动状态。安装了桌面的系统在用户态启动期间由 Plymouth 显示启动画面。
高级菜单保留诊断暂停和关闭内核日志颜色的选项。

完整启动检查使用每次独立的 qcow2 overlay，验证实际 ext4 根目录和引导确认::

    python3 tools/test_arch_systemd_qemu.py --disk out/arch-root/verify/images/reliefos.raw --output out/arch-root/verify/ci/arch-systemd

入口检查官方 systemd PID 1、ESP 挂载、核心服务、启动确认及包数据库，并保留串口日志
和结果。测试 VM 通过 ``systemd.run`` 执行附加只读 FAT 磁盘中的检查脚本。
退出时删除 overlay、FAT 和临时截屏；仅指定 ``--screenshot`` 时保留截图。

两代内核升级检查复用已装配的磁盘和构建缓存，运行以下入口::

    bash tests/integration/arch-kernel-upgrade-build.sh out/arch-root/verify

该入口用一次性密钥签名两代 testing RPR，将第二代 VirtIO 块驱动配置为模块，
通过真实 HTTP 仓库执行来宾 ``pacman -Syu`` 和引导钩子。BIOS 与 UEFI 分别检查
新版启动确认、模块卸载与加载及块设备读取、手动选择上一版、未确认启动后的自动回退。
成功与失败启动分支从同一次已同步的升级事务创建独立 overlay。

串口日志和逐阶段结果保存在 ``O/ci/arch-kernel-upgrade/``。退出时删除
测试 overlay、临时构建输出和签名密钥，默认不保留截图。
第一代配置需要 ``CONFIG_VIRTIO_BLK=y``，宿主需要完整启动检查使用的 QEMU、OVMF、
mtools、dosfstools、Pillow 与 Tesseract。

制作离线安装 ISO
----------------

用已签名的 testing 快照和目标系统更新时使用的 RPR 地址在同一个构建目录制作安装介质::

    RPR_SNAPSHOT=/path/to/output/rpr-testing/SNAPSHOT_ID RPR_SIGNING_FINGERPRINT='YOUR_FULL_FINGERPRINT' RPR_SERVER_URL=https://testing.example.org/rpr make O=/path/to/output installer

输出为 ``O/images/reliefos-installer.iso``。GRUB 支持 BIOS 和 UEFI，并提供图形和文本安装入口。
构建时同步 Arch 软件包索引，以同一份索引解析并收集 IceWM、Xfce 和纯控制台所需的包。
Arch 和 RPR 的索引、软件包和签名随 ISO 发布。安装时只读挂载介质，格式化前检查
RPR 索引签名和所选配置的包签名。pacman 随后从 ISO 读取软件包、写入目标系统并执行钩子。
软件包位于 ISO 文件系统内，安装过程中直接从介质读取。
可选择安装后的桌面、时区、语言和 swap，完成后联网使用 ``pacman -Syu`` 更新。

安装器使用目标根的已安装软件包数据库核验内核包，并生成启动载荷。
引导工具支持本地查询时，启动载荷生成与目标根的独立 pacman 密钥环初始化并行。
卸载目标 API 文件系统前，安装器会等待密钥环初始化完成并关闭其 GnuPG 守护进程。
glibc 版本与 locale 配置匹配时复用介质的三语 locale 数据。纯控制台安装在内核 ABI 和
早期用户态版本匹配时复用已经校验的通用 dracut 归档，并仍在目标根生成模块索引、
校验软件包和发布启动载荷。桌面安装在目标系统生成包含其 Plymouth 主题的 dracut 归档。

配置内核
========

``make defconfig`` 有序重置 ReliefOS 与 ReliefNT 的默认配置。内核输出默认
在 ``O/reliefnt``；``RELIEFNT_O=`` 可指定另一输出目录，相对路径从调用
顶层 make 的目录解析。默认将生产部件内置；普通构建及 OS 的
``olddefconfig`` 不重置已有内核选择。

用以下目标编辑同一内核输出的配置::

    make kernel-menuconfig
    make kernel-olddefconfig
    make kernel-allmodconfig

前者打开 ReliefNT 原生菜单，第二个保留已有选择并解析新增选项，第三个将
支持独立模块的部件选为 ``m``。内核与 OS 分别持有配置，应用、镜像和
QEMU 选项继续在 OS 菜单中配置。仅已完成运行时边界的部件才提供 ``m``。

增量与排错
==========

用 ``V=1`` 查看命令，``make --trace`` 查看依赖，``make -n`` 预览。
产品锁覆盖隔离容器的整个调用。不同输出目录可并行。
原版 Kbuild 的 .cmd 与 fixdep 跟踪命令、源码和头文件依赖。

clean 保留配置；distclean 同时清配置。它们只清有所有权标记的输出树，
不删除共享下载缓存或用户旧镜像。
