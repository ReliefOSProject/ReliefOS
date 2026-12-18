======================
Network Controller
======================

从桌面菜单打开 Network Controller，或运行 ``network-controller``。
界面按接口显示链路、地址、路由和流量，提供配置、DHCP 续租、DNS 查询和
诊断输出。默认由 systemd-networkd 管理有线网络，由 systemd-resolved 提供 DNS。

每个接口可选择自动（DHCP）、静态 IPv4 或禁用。静态配置需要 IPv4 地址及
前缀，可指定网关。DNS 可由网络自动获得，或使用 Cloudflare 或自定义 DNS。
自定义 DNS 会关闭该接口通过 DHCP 和 IPv6 路由器通告获取的 DNS。
其他接口的配置仍由各自的 systemd 文件决定。

保存与应用
==========

管理员授权后，界面为该接口保存
``/etc/systemd/network/20-reliefos-<接口>.network``，再调用
``networkctl reload`` 和 ``networkctl reconfigure``。修改结果及系统命令
的错误会显示在界面。DHCP 续租使用 ``networkctl renew``，只用于自动地址模式。
未单独配置的物理有线接口由发行版提供的 ``89-reliefos-wired.network`` 处理。

管理员也可直接检查 live 状态::

    networkctl status
    networkctl status eth0
    resolvectl status
    resolvectl query example.org
    journalctl -u systemd-networkd -b

``eth0`` 应换成实际接口名。静态配置或断开网卡前，确认远程会话是否依赖该接口。
IPv6 和 DNS 自动配置见 :doc:`ipv6`。

Wi-Fi 热点选择
==============

运行 ``network-controller --wifi``，或点击 IceWM 托盘中的无线图标，打开
FLTK 热点列表。Network Controller 的 Network 菜单也提供此入口。
托盘进程通过 XEmbed 接入桌面，管理员认证在打开选择窗口时进行。
``network-controller --tray`` 可手动启动托盘入口，软件包同时提供
``/etc/xdg/autostart/reliefos-wifi.desktop``。

选择无线接口后，Scan 发起真实扫描。列表显示 SSID、信号、安全性与关联状态，
选中热点后显示 BSSID 和频率。Connect 与 Disconnect 等待内核异步结果，
拒绝、超时和链路消失均按实际状态显示。SSID 按字节保留身份，显示时转义
控制字符与非法 UTF-8，相同名称的多个接入点通过 BSSID 区分。

当前连接功能支持开放热点。受保护热点与隐藏 SSID 显示在扫描结果中，
连接按钮按支持范围禁用。WPA2/WPA3 密钥协商及真实无线网卡驱动仍待实现。

无线关联成功后，systemd-networkd 根据
``89-reliefos-wireless.network`` 的 ``Type=wlan`` 匹配接口，自动获取 DHCP
地址并接受 IPv6 路由器通告。窗口持续刷新实际关联和 IPv4 地址。
可用标准工具核对状态::

    iw list
    iw dev
    iw dev wlan0 scan dump
    iw dev wlan0 link
    networkctl status wlan0

QEMU 桌面验证
=============

ReliefNT 的可选 ``CONFIG_QEMU_WLAN`` 驱动配合项目 AP 夹具提供可控的
FullMAC station。其标准 nl80211 控制接口与网络数据路径供后续硬件驱动复用。
专用测试通过 QEMU ivshmem 传递扫描、关联及以太网数据，使用私有 Slirp
网络执行 DHCP 和 TCP 回显。

通过根 Makefile 构建启用该选项的内核与 ``network-controller``，在专用
Arch 构建容器中安装 IceWM、Xorg、FLTK、iw、systemd、``xorg-xwininfo``、
``xorg-xprop`` 及 Imlib2 图像加载器所需的运行依赖。
将当前源码复制至容器 ``/src``，应用构建输出指定为 ``/build-wifi`` 后运行::

    python3 tools/test_wlan_qemu.py \
        --kernel out/wlan/generated/system/kernel.sys \
        --output out/wlan-headless
    python3 tools/test_wlan_desktop_qemu.py \
        --kernel out/wlan/generated/system/kernel.sys \
        --container reliefos-wlan-desktop-qa \
        --output out/wlan-desktop

桌面测试使用独立的内存根文件系统与 QEMU 进程，验证托盘、扫描、拒绝、
超时、关联、自动 DHCP、绑定无线接口的 TCP 回显、断开和窗口管理器重启，
并在输出目录保存串口日志、真实屏幕截图与传输计数。
QEMU 结果覆盖虚拟设备及桌面集成。VMware 与实机无线连接尚待验收。
