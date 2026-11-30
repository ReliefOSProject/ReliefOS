==================
Xorg、XDM 与 IceWM
==================

会话
====

开发中的 Arch/systemd 根文件系统通过 ``make arch-rootfs`` 装配。
``ARCH_DESKTOP=icewm`` 为默认值，``xfce`` 为实验选项，``console`` 用于控制台。
前置步骤和各选项的归档名称见 :doc:`../kbuild/building`。
QEMU/KVM 的 BIOS 路径已验证普通用户 XDM 登录、IceWM、st、XDG 自启动、
用户 systemd 与 D-Bus、中英日 UTF-8 locale，以及注销后再次登录。
普通用户执行 ``systemctl reboot`` 后，系统重新进入 XDM 登录界面。
Xfce 和 VMware 验证尚未完成。

图形配置安装 testing RPR 的 ``reliefos-desktop`` 和 ``reliefos-st``，依赖官方
Arch ``xorg-xdm``、Xorg 和 IceWM 包。装配时启用官方 ``xdm.service``，
建立 ``display-manager.service`` 别名并选择 ``graphical.target``。
XDM 使用官方包的 ``/etc/pam.d/xdm`` 完成 PAM 登录，再以已认证用户身份执行
``/usr/lib/reliefos/xdm-session``。服务覆盖配置位于
``/usr/lib/systemd/system/xdm.service.d/50-reliefos.conf``。

``/etc/reliefos/desktop-session`` 保存一行 ``icewm`` 或 ``xfce``，默认是 ``icewm``。
会话脚本分别调用 ``icewm-session`` 或 ``startxfce4``，也接受用户可执行的
``~/.xsession``。``console`` 装配选择 ``multi-user.target``。

IceWM 的 ``/etc/icewm/startup`` 调用
``dex --autostart --environment ICEWM`` 处理 XDG 自启动，并启动终端。
Xfce 分支通过 ``startxfce4`` 交给 Xfce 会话管理自启动。

旧 musl/APK 构建路径的会话
==========================

旧 musl/APK 原生产品的图形链为内核、PID 1、Xorg、XDM、IceWM。XDM 完成 PAM 登录后，
IceWM 和应用使用普通用户身份运行；不要用 root 桌面代替正常授权。
终端为 st，默认浏览器为 NetSurf。图形载荷使用锁文件中 ``feature=xorg`` 的依赖；
当前 Alpine 基线为 ``v3.24``，Mesa 26.3.1 与 LLVM 23 图形运行库使用
锁定 SHA 和签名的官方 edge APK，以提供未修改的 VirGL 驱动。
准备依赖使用 ``make fetch``。
首次配置及真实运行测试必须区分 QEMU 与 VMware。

Xorg 自动探测设备。在具备已实现 DRM 能力时使用 modesetting/glamor，
否则使用 framebuffer。XDM 的 Xorg wrapper 为 VirtIO-GPU 生成
``/run/X11/xorg-virtio.conf``，
开启硬件光标和 page flip。显式指定 ``-config`` 或 ``-configdir`` 时尊重
管理员配置。检查实际 Xorg/Mesa 日志与绘制结果，不能只看显卡名称。

旧构建路径的 VirtIO-GPU 运行
============================

QEMU/KVM 可在原生入口选择 2D 或 VirGL；不指定时仍使用原来的 VGA::

    make run QEMU_GPU=virtio QEMU_BOOT=bios
    make run QEMU_GPU=virgl QEMU_BOOT=uefi

VirGL 默认使用 ``gtk,gl=on``，需要宿主支持 OpenGL 的 QEMU、virglrenderer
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
速率属于观察值，不能作为桌面 FPS。VMware 验证未完成。

主题与菜单
==========

Arch/systemd 的 XDM 覆盖配置位于 ``/etc/reliefos/xdm/``，包括
``xdm-config``、``Xservers`` 和 ``Xresources``。旧 musl/APK 路径使用
``/etc/X11/xdm/``。IceWM 的背景、颜色和装饰由 IceWM 主题决定。
IceWM 的 preferences、theme、menu、toolbar、keys、winoptions 和 startup
沿用 ``/etc/icewm/``。``/usr/etc/icewm`` 链接到该目录，接通官方包编译时的
系统配置搜索路径。用户的 ``~/.icewm/`` 可覆盖系统配置。
``/etc/reliefos/icewm/`` 保存终端及关于对话框的辅助脚本。

修改键位或会话配置后需要重新加载 IceWM 或重新登录。自定义菜单应保留按功能
分组的应用入口。旧 musl/APK 产品的 Win+Shift+S 启动 ReliefCapture；用户自定义 keys 覆盖默认键位时
需自行合并该绑定。

用户目录与快捷方式
==================

登录会话运行上游 ``xdg-user-dirs-update``，按用户语言初始化 Desktop、Documents、
Downloads 等目录。Arch/systemd 路径在 ``/usr/lib/reliefos/xdm-session`` 中执行该步骤。

旧 musl/APK 产品的安装器和账户种子只准备主目录与配置模板。
Fileman 及下载路径读取 ``$XDG_CONFIG_HOME/user-dirs.dirs``；未设置有效的
``XDG_CONFIG_HOME`` 时使用 ``~/.config/user-dirs.dirs``。桌面由
``XDG_DESKTOP_DIR`` 决定，下载位置由 ``XDG_DOWNLOAD_DIR`` 决定。未配置或
禁用的特殊目录回退到主目录。配置只按路径数据读取，不执行其中的 shell 代码。

旧 musl/APK 产品中，Fileman 的“创建快捷方式”可选择桌面或当前目录，应用使用标准 ``.desktop``，
已有应用启动项保留名称、图标、文件参数和终端设置；普通文件与文件夹使用 POSIX
符号链接。创建操作不覆盖同名文件，自动选择新的名称。打开应用启动项时复用系统
GLib ``gio launch``，由上游处理 Exec 转义、字段码、工作目录和终端启动规则。
IceWM 的应用菜单继续通过 ``icewm-menu-fdo`` 读取标准应用入口。

``~/.icewm`` 是窗口管理器配置目录，桌面图标的显示仍需独立图标管理器；创建
快捷方式不会自动增加桌面图标服务。更新不会删除或移动用户已有文件或个人目录。
旧版私有快捷方式不再解析；已有的此类快捷方式需重新创建为标准启动项或符号链接。

中文与故障排查
==============

旧 musl/APK 产品的原生 C++ 应用使用 FLTK gtk+ 控件、系统中文字体和 UTF-8。
显示字体、键盘布局和输入法是不同配置，见 :doc:`../userspace-api/locale`。
密码输入不能交给第三方输入法。

记录启动固件、CPU/内存、Xorg 日志、用户身份、主题和复现步骤。
通过 VT 切换或串口确认系统是否仍可调度，再区分 Xorg、窗口管理器和应用故障。
编译压力下的拖动与硬关机后的锁文件问题见 :doc:`limitations`。

上游登录管理器的程序名为 ``xdm``；它与 IceWM 的会话和主题配置分别维护。

源码与兼容边界
==============

旧 musl/APK 图形产品交付 Xorg、XDM、IceWM 和已迁移的图形应用。旧自研桌面、私有窗口
传输、对应 SDK 窗口头文件和 ELF 窗口接口均已删除，不提供兼容服务或空实现。
内核保留标准 framebuffer、DRM 和 evdev 设备接口，不再包含内置桌面绘制。

尚未迁移的图形客户端源码继续保留在 ``userland/apps/``，但不在组件菜单、
构建清单、安装包或启动菜单中。终端使用 st，浏览器使用 NetSurf。旧的设置、
设备管理及协议演示程序需迁移到 X11 后才能重新加入；保留源码不表示它们
仍可编译或运行。第三方上游源码及其许可证保留，旧窗口平台适配层已移除。

这是旧图形 API 的破坏性移除。现有应用需迁移至 FLTK/X11；进程快照、
CPU 亲和性和单调时钟声明位于 ``<reliefos/system.h>``，独立 framebuffer
辅助接口位于 ``<reliefos/fb.h>``。重新生成 SDK 并重新链接应用，不要混用旧库。
