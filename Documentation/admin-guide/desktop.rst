==================
Xorg、XDM 与 IceWM
==================

会话
====

通过 ``make rootfs`` 装配开发根文件系统。
``ARCH_DESKTOP=icewm`` 为默认值，``xfce`` 为实验选项，``console`` 用于控制台。
前置步骤和各选项的归档名称见 :doc:`../kbuild/building`。
QEMU/KVM 的 BIOS 路径已验证普通用户 XDM 登录、IceWM、st、XDG 自启动、
用户 systemd 与 D-Bus、中英日 UTF-8 locale，以及注销后再次登录。
普通用户执行 ``systemctl reboot`` 后，系统重新进入 XDM 登录界面。
实验性 Xfce 也已通过普通用户 XDM 登录检查。

图形配置安装 testing RPR 的 ``reliefos-desktop`` 和 ``reliefos-st``，依赖官方
Arch ``xorg-xdm``、Xorg 和 IceWM 包。装配时启用官方 ``xdm.service``，
建立 ``display-manager.service`` 别名并选择 ``graphical.target``。
XDM 使用官方包的 ``/etc/pam.d/xdm`` 完成 PAM 登录，再以已认证用户身份执行
``/usr/lib/reliefos/xdm-session``。服务覆盖配置位于
``/usr/lib/systemd/system/xdm.service.d/50-reliefos.conf``。

安装介质和桌面使用 RPR 的 ``xf86-video-fbdev``、``xf86-input-evdev`` 和
``xf86-input-libinput``。
构建时从固定版本和校验和的上游源码编译，使用构建根中的 ``xorg-server-devel``，
并将运行依赖锁定到同版本的 ``xorg-server``。更新 Xorg 时同步重建三款驱动，
软件包的发布序号随主仓提交递增。
构建根安装服务器 SDK 和驱动开发库，图形运行根通过 RPR 安装重建后的驱动。
``fbdev`` 在加载后继续载入 ``fbdevhw`` 子模块，构建采用 Arch 官方包的延迟符号绑定配置，
移除该驱动的 ``-fno-plt`` 和 ``-Wl,-z,now`` 编译及链接选项。

``/etc/reliefos/desktop-session`` 保存一行 ``icewm`` 或 ``xfce``，默认是 ``icewm``。
会话脚本分别调用 ``icewm-session`` 或 ``startxfce4``，也接受用户可执行的
``~/.xsession``。``console`` 装配选择 ``multi-user.target``。

IceWM 的 ``/etc/icewm/startup`` 调用
``dex --autostart --environment ICEWM`` 处理 XDG 自启动，并启动终端。
Xfce 分支通过 ``startxfce4`` 交给 Xfce 会话管理自启动。

欢迎窗口与新年动画
==================

图形桌面默认在登录时打开 ReliefOS Hello。窗口提供官网和源代码仓库入口，
使用当前账户的默认浏览器。取消勾选“登录时显示”会为该账户保存 XDG
自启动覆盖，可从菜单再次打开窗口并恢复自启动。

点击“交互式桌面教程”可以练习鼠标单击、双击、右击、滚动和拖动，以及常见的标签页、
下拉菜单和复选框。教程中的选项只影响练习预览。

ReliefOS Hello 和“关于 ReliefOS”（``osver``）都可打开“许可证和贡献者”。
许可证页显示随软件包安装的 Apache 2.0 原文。贡献者页在打开时通过
GitHub API 读取 ReliefOS 与 ReliefNT 仓库的名单和提交次数，可手动刷新。
离线或 API 出错时，窗口会显示实际请求状态，许可证页仍可使用。

每年 1 月 1 日，以当前账户的本地日期为准，图形会话会播放约 10 秒烟花动画。
每个账户每年自动播放一次，按 Esc 可提前关闭。图形安装环境也提供这两个功能，
它的用户配置保存在临时会话中。

图形设备
========

Xorg 自动探测设备。在具备已实现 DRM 能力时使用 modesetting/glamor，
否则使用 framebuffer。XDM 的 Xorg wrapper 为 VirtIO-GPU 生成
``/run/X11/xorg-virtio.conf``，
开启硬件光标和 page flip。显式指定 ``-config`` 或 ``-configdir`` 时尊重
管理员配置。检查实际 Xorg/Mesa 日志与绘制结果，不能只看显卡名称。

电池电量
========

IceWM 启动时从 ``/sys/class/power_supply/`` 查找电池，并在任务栏显示原生
电量进度条。将鼠标停在进度条上可查看百分比、充电状态或剩余时间估算。
``TaskBarShowAPMAuto`` 控制自动显示，``TaskBarShowAPMGraph`` 可在电量图和文字之间切换。

默认浏览器
==========

IceWM 与实验性 Xfce 的安装配置默认安装 Ladybird。IceWM 工具栏提供浏览器入口，
应用菜单使用上游的 ``org.ladybird.Ladybird.desktop`` 启动项。
``/etc/xdg/mimeapps.list`` 将 HTTP、HTTPS、HTML 和 XHTML 的默认关联设为 Ladybird，
用户的 XDG 默认应用设置优先。

Xfce 会话通过 ``/etc/reliefos/xdg/xfce4/helpers.rc`` 选择 Ladybird，
并从 ``/usr/share/xfce4/helpers/org.ladybird.Ladybird.desktop`` 读取启动命令。
用户的 ``~/.config/xfce4/helpers.rc`` 和显式 ``XDG_CONFIG_DIRS`` 配置优先。

浏览器包来自 Ladybird 官方仓库 ``https://pacman.ladybird.org/$arch``，
配置位于 ``/etc/pacman.d/ladybird.conf``。``reliefos-keyring`` 提供固定指纹的公钥，
pacman 对数据库和软件包执行强制签名验证。安装介质包含浏览器及其依赖，
安装后的更新使用 ``pacman -Syu`` 或 ``reliefos-update``。

鼠标与游戏
==========

Xorg 从 ``/dev/input/event1`` 读取 PS/2 和 USB 鼠标的相对位移。VMware
集成指针通过 ``/dev/input/event2`` 提供独立的绝对坐标，滚轮在相对设备上报。
升级时使用随 ``reliefos-desktop`` 提供的新配置。保留自定义
``/etc/X11/xorg.conf`` 的系统可从 ``.pacnew`` 合并 VMware 输入设备定义。

如果虚拟机只传入绝对坐标，依赖 X11 光标回中的游戏需要切换到相对鼠标输入。
在默认内建鼠标驱动下，可通过内核启动参数 ``mouse.vmmouse=0`` 关闭 VMware
绝对指针集成并使用 PS/2 相对输入，游戏运行时由虚拟机捕获鼠标。

Dell G3 3779 触摸板
-------------------

图形安装器和已安装桌面的 Xorg 通过 udev 发现 HID-over-I²C 触摸板，由 libinput
处理指针移动、按下点击和双指滚动。可先用 UEFI 进入安装介质的
``Install ReliefOS``，在选择磁盘前测试光标、拖动窗口和列表滚动。
在图形界面按 Ctrl+Alt+F2 切到控制台，再按 Alt+F1 返回确认触摸板继续响应。

在 root 控制台检查设备名称、udev 分类和驱动日志::

    cat /sys/class/input/event3/device/name
    udevadm info -q property -n /dev/input/event3 | grep '^ID_INPUT_TOUCHPAD='
    dmesg | grep -F 'i2c-hid'

设备名称包含固件实际启用的型号，例如 ``DELL086F Touchpad``。
若缺少 ``event3``，先检查输入设备列表和驱动日志::

    cat /sys/class/input/input*/name
    dmesg | grep -F 'i2c-hid'

驱动通过 ACPI ``PNP0C50``、``ACPI0C50`` 兼容标识发现设备。
固件 DSDT 可能同时包含多个 Dell 型号字符串，当前启用的型号由 ACPI 求值确定。
初始化失败日志包含实际设备型号、阶段和错误码。

安装介质的 ``Install ReliefOS (diagnostics and root shell)`` 提供 root
调试终端，启动后按 Alt+F2。若升级保留了自定义 ``/etc/X11/xorg.conf``，
将 ``.pacnew`` 中的 ``AutoAddDevices`` 设置和相关 ``InputClass``
合并到本机配置。

VirtIO-GPU 运行
==================

QEMU/KVM 可在原生入口选择 2D 或 VirGL；不指定时仍使用原来的 VGA::

    make run QEMU_GPU=virtio QEMU_BOOT=bios
    make run QEMU_GPU=virgl QEMU_BOOT=uefi QEMU_DISPLAY=gtk,gl=on

VirGL 需要支持 OpenGL 的 QEMU、virglrenderer
和可访问的 render node。可以通过 ``QEMU_DISPLAY`` 指定 EGL-headless 等
显示后端。

检查 Xorg 日志中的 ``glamor initialized``、``virgl`` 和 DRI2/DRI3 状态。
内核未协商 VirGL 时不提供 render node，不能将软件 renderer 当成硬件加速。
Linux VirtGPU ioctl、legacy KMS、同设备 PRIME 和 sync_file 已实现；
atomic KMS、跨设备共享、syncobj、blob 及 Venus/Vulkan 不在当前支持范围。

``tools/test_virtgpu_qemu.py`` 使用新建的私有测试目录启动真实来宾，可检查
2D、VirGL、BIOS/UEFI、Xorg/IceWM/Fileman、控制台恢复、panic 及模块重载。
用匹配内核的 ``--module-root`` 指向 modules_install 根目录验证 drm.ko。
EGL 探针通过 ``sh tools/build-virtgpu-egl-probe.sh ROOT OUTPUT`` 编译，
ROOT 须含完整来宾运行库；宿主只提供 EGL/GLES2/GBM 头文件，链接使用来宾库。
探针检查实际 renderer、着色器、三角形像素与销毁；打印的 64×64 离屏 draw
速率属于观察值，不能作为桌面 FPS。

控制台
======

控制台使用 ReliefNT 的 UTF-8 字体渲染与内建键盘映射。
``reliefos-boot`` 为 ``systemd-vconsole-setup.service`` 安装设备条件，
仅在内核提供真实 ``/dev/vcsN`` 屏幕设备时执行上游字体及键位配置，
同一条件也进入 dracut initramfs。当前内核尚未提供这些屏幕设备以及完整
Linux VT 字体、键位配置接口，因此使用内建控制台设置。X11 键位与输入法
由桌面会话配置。

启动画面
========

IceWM 和 Xfce 使用 Arch 官方 ``extra/plymouth`` 软件包。启动画面采用深蓝背景、
居中的 ReliefOS 蓝色叶子 Logo 和屏幕顶部的细进度条。Logo 下方的 ``Starting...``
以每秒 30 帧显示从左到右的灰白文字扫光，约 1.6 秒循环一次。
Plymouth 根据启动耗时估算阶段内的进度，切换根目录、启动系统服务和交接图形会话时更新阶段。
关机和重启沿用相同排版，分别显示 ``Shutting down...`` 和 ``Restarting...``，
顶部使用移动指示条表示正在处理退出工作。
主题使用 Plymouth 的 script 插件，画面由用户态通过 DRM 或 fbdev 绘制。
配套内核提供 framebuffer 的 sysfs 设备身份，并保持重复 ``KDSETMODE`` 调用的幂等性。
服务使用官方 ``--no-boot-log`` 选项，启动日志保存在 journal 中。

已安装系统如果有 ``/dev/fb0`` 且没有 DRM 显卡设备，启动脚本短暂等待该设备的
udev 事件处理完成，让 Plymouth 用正确的设备路径绘制主题。有 DRM 显卡设备时
使用 Plymouth 的常规设备发现。

图形启动时，启动器在 Xorg 接管 tty1 之前执行 ``plymouth quit``，让 Plymouth
停止绘制并释放显示设备。Xorg 使用自己的根窗口背景，标准输入保持连接 tty1，
标准输出和错误写入 ``/var/log/reliefos-xorg-console.log``，服务器完整日志位于
``/var/log/Xorg.0.log``。Xorg 启动失败时，安装器恢复文本安装界面。

安装介质的图形入口在 initramfs 中使用引导 framebuffer 显示动画，随后查找介质并解包启动文件。
早期环境通过标准 ``/etc/initrd-release`` 标识身份，Plymouth 根据该标记保留跨根目录切换的进程，
并通过官方 ``update-root-fs`` 命令交接到实际运行根。
发行版主题配置写入 ``/run/plymouth/plymouthd.defaults`` 并随挂载一起交接，供后续关机和重启使用。
动画在切换到 systemd 后继续显示，直到 Xorg 接管显示设备。若早期 framebuffer 不可用，
systemd 会在切换根目录后尝试启动 Plymouth。
文本和诊断入口保留控制台输出，纯控制台安装不包含 Plymouth。
在启动画面中按 Esc 可切换到启动详情。也可在 GRUB 的启动项内添加
``plymouth.enable=0``，或选择高级菜单的诊断入口。
使用旧 GRUB 配置的桌面系统升级后，可在默认启动项的内核参数补上
``splash plymouth.graphical``。
主题文件安装在 ``/usr/share/plymouth/themes/reliefos/``，发行版默认配置位于
``/usr/share/reliefos/plymouth/plymouthd.defaults``。管理员可在
``/etc/plymouth/plymouthd.conf`` 选择其他主题，更新后运行 ``reliefos-boot-update / /boot``
将配置写入下一次启动使用的 initramfs。
通过 pacman 安装、升级或移除 Plymouth 和桌面配置包时，软件包钩子会自动更新 initramfs。

主题与菜单
==========

Arch/systemd 的 XDM 覆盖配置位于 ``/etc/reliefos/xdm/``，包括
``xdm-config``、``Xservers`` 和 ``Xresources``。IceWM 的背景、颜色和装饰由 IceWM 主题决定。
IceWM 的 preferences、theme、menu、toolbar、keys、winoptions 和 startup
沿用 ``/etc/icewm/``。``/usr/etc/icewm`` 链接到该目录，接通官方包编译时的
系统配置搜索路径。用户的 ``~/.icewm/`` 可覆盖系统配置。
``/etc/reliefos/icewm/`` 保存终端及关于对话框的辅助脚本。

IceWM 的系统默认主题是 ``light/default.theme``，采用 ReliefOS 的浅色 Arc 风格。用户自己选择的主题优先。

修改键位或会话配置后需要重新加载 IceWM 或重新登录。自定义菜单应保留按功能
分组的应用入口。默认的 Win+Shift+S 启动 ReliefCapture；用户自定义 keys 覆盖默认键位时
需自行合并该绑定。

用户目录与快捷方式
==================

登录会话运行上游 ``xdg-user-dirs-update``，按用户语言初始化 Desktop、Documents、
Downloads 等目录。该步骤由 ``/usr/lib/reliefos/xdm-session`` 执行。

Fileman 及下载路径读取 ``$XDG_CONFIG_HOME/user-dirs.dirs``；未设置有效的
``XDG_CONFIG_HOME`` 时使用 ``~/.config/user-dirs.dirs``。桌面由
``XDG_DESKTOP_DIR`` 决定，下载位置由 ``XDG_DOWNLOAD_DIR`` 决定。未配置或
禁用的特殊目录回退到主目录。配置只按路径数据读取，不执行其中的 shell 代码。

Fileman 的“创建快捷方式”可选择桌面或当前目录，应用使用标准 ``.desktop``，
已有应用启动项保留名称、图标、文件参数和终端设置；普通文件与文件夹使用 POSIX
符号链接。创建操作不覆盖同名文件，自动选择新的名称。打开应用启动项时复用系统
GLib ``gio launch``，由上游处理 Exec 转义、字段码、工作目录和终端启动规则。
IceWM 的应用菜单继续通过 ``icewm-menu-fdo`` 读取标准应用入口。

``~/.icewm`` 是窗口管理器配置目录，桌面图标的显示仍需独立图标管理器；创建
快捷方式不会自动增加桌面图标服务。更新不会删除或移动用户已有文件或个人目录。
旧版私有快捷方式不再解析；已有的此类快捷方式需重新创建为标准启动项或符号链接。

中文与故障排查
==============

原生 C++ 应用通过 ``reliefos_fltk::init()`` 使用 TigerVNC 衍生的现代 FLTK 主题、系统中文字体和 UTF-8。
按钮、输入框、菜单、列表、表格、树、标签页、滚动条、进度条和文件对话框共享浅色样式。
需要解析 X11 命令行选项的窗口使用 ``reliefos_fltk::show()`` 恢复共享主题。
显示字体、键盘布局和输入法是不同配置，见 :doc:`../userspace-api/locale`。
密码输入不能交给第三方输入法。

记录启动固件、CPU/内存、Xorg 日志、用户身份、主题和复现步骤。
通过 VT 切换或串口确认系统是否仍可调度，再区分 Xorg、窗口管理器和应用故障。
编译压力下的拖动与硬关机后的锁文件问题见 :doc:`limitations`。

上游登录管理器的程序名为 ``xdm``；它与 IceWM 的会话和主题配置分别维护。
