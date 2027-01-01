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

点击 IceWM 托盘中的无线图标可在任务栏旁打开热点菜单。单击菜单外或按 Esc
即可收起。菜单先读取已有扫描记录，扫描、连接或断开时按需请求管理权限。
已连接时，图标根据 nl80211 返回的 dBm 读数点亮一至三道弧线。网卡缺少读数时，
仍可从图标确认连接状态。
``network-controller --wifi`` 和 Network Controller 的 Network 菜单提供独立窗口。
``network-controller --tray`` 可手动启动托盘入口，软件包同时提供
``/etc/xdg/autostart/reliefos-wifi.desktop``。

选择无线接口后，Scan 发起真实扫描。列表显示 SSID、信号、安全性与关联状态，
选中热点后显示 BSSID 和频率。Connect 与 Disconnect 等待内核异步结果，
拒绝、超时和链路消失均按实际状态显示。SSID 按字节保留身份，显示时转义
控制字符与非法 UTF-8，相同名称的多个接入点通过 BSSID 区分。

连接窗口支持开放热点、WPA2-Personal（PSK/CCMP）和 WPA3-Personal（SAE）。
WPA2/WPA3 过渡热点使用 SAE。隐藏 SSID 和企业认证热点可在扫描列表中查看。
密码窗口使用遮罩输入，WPA2 接受 8–63 字节口令或 64 位十六进制密钥，
WPA3 接受 1–255 字节口令。取消密码窗口会结束本次连接操作。

受保护热点由 wpa_supplicant 完成认证。选择器按接口复用控制服务，或启动
``reliefos-wifi@<接口>.service``。连接失败时清理候选网络并恢复此前的选择。
提交的 SSID、BSSID、频率和安全策略取自打开密码窗口时的热点，
后台列表刷新期间保持该连接身份。

安装后的系统通过 ReliefOS 服务成功认证 WPA2 或 WPA3 热点后，
把凭据写入 ``/var/lib/reliefos-wifi/``。目录和配置文件仅 root 可访问，
权限分别为 ``0700`` 和 ``0600``。同一网卡可保存多个网络，
再次连接同名热点成功后更新该网络的凭据。
启动时 systemd 在网卡就绪后启动服务，由 wpa_supplicant 扫描，
匹配保存的 SSID 和安全方式后自动连接。保存的配置不锁定 BSSID 或频率，
同名同安全方式的多个接入点均可使用。手动断开后，下次开机仍会自动连接。
自管 wpa_supplicant 的接口由其现有服务管理凭据。

同一接口的认证连接、断开和失败回滚使用进程间互斥。其他选择窗口同时操作时
收到忙碌提示，可在当前操作结束后重试。运行目录内的空锁文件按接口保留，
进程关闭后释放锁，文件权限为 ``0600``。

AC 9462 开发驱动已提供 WPA2-PSK/CCMP、WPA3-SAE 外部认证、PMF 和密钥接口。
这些安全路径已有宿主协议回归，图形界面的密码与状态处理已有 QEMU 夹具回归。
系统挂起恢复依赖平台电源生命周期，仍待实现。

系统软件包清单包含 ``linux-firmware-intel``、``iw``、``wpa_supplicant``
和提供 ``iwctl`` 的官方 ``iwd`` 软件包，根文件系统组装检查 API-46 固件、
``wpa_cli``、``iwctl``、iwd 守护进程和服务文件的安装情况。
AC 9462 使用 ``iwlwifi-9000-pu-b0-jf-b0-46.ucode`` 或其 ``.zst`` 文件。

``iwctl`` 通过 iwd 的 D-Bus 服务管理无线连接。上游 iwd 在启动时检查
Linux ``AF_ALG`` 加密接口，当前 ReliefNT 缺少该接口，iwd 会在自检时退出。
运行 ``iwctl --help`` 可核对工具安装，``pacman -Q iwd`` 可查看软件包版本。

Installer ISO 的运行环境也包含这些工具、固件和 Network Controller，
专用 IceWM 会话自动启动 Wi-Fi 托盘，任务栏提供 ``Wi-Fi`` 入口。
关闭安装器时会回收该会话启动的托盘进程。安装期间连接的临时网络随运行环境重启清除。

内置 AC 9462 驱动在早期用户态启动前请求固件，因此安装介质的小型 initramfs
和安装系统的 dracut 归档都需要包含 API-46 固件，以及发行版固件符号链接的目标。
``40-reliefos-early-firmware.conf`` 为两种归档提供相同的文件清单。
若日志出现 ``firmware-request result=-2``，说明此时固件路径无法访问。
内置驱动随内核初始化，可直接通过 ``dmesg | grep -i iwl`` 查看结果。

无线关联成功后，systemd-networkd 根据
``89-reliefos-wireless.network`` 的 ``Type=wlan`` 匹配接口，自动获取 DHCP
地址并接受 IPv6 路由器通告。窗口持续刷新实际关联和 IPv4 地址。
可用标准工具核对状态::

    iw list
    iw dev
    iw dev wlan0 scan dump
    iw dev wlan0 link
    networkctl status wlan0

可在独立终端观察选择器启动的认证服务与地址配置。

.. code-block:: sh

    sudo wpa_cli -p /run/reliefos-wifi -i wlan0 status
    journalctl -u reliefos-wifi@wlan0.service -b
    networkctl status wlan0

使用自管 wpa_supplicant 服务时，可准备权限为 ``0600`` 的接口配置文件。
配置中的 SSID、安全策略及凭据应与接入点一致。WPA2 使用 ``key_mgmt=WPA-PSK``
与 CCMP，WPA3 使用 ``key_mgmt=SAE`` 与 ``ieee80211w=2``。
当前 AC 9462 实现使用 legacy 20 MHz，单播数据按最终协商速率逐级重试，
管理帧和组播使用基本速率。吞吐量优化和省电能力仍待完善。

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
        --kernel out/wlan/generated/system/rntImage \
        --output out/wlan-headless
    python3 tools/test_wlan_desktop_qemu.py \
        --kernel out/wlan/generated/system/rntImage \
        --container reliefos-wlan-desktop-qa \
        --output out/wlan-desktop

当同一次构建以 ``CONFIG_IWL9000=m`` 生成模块时，可为第一个命令增加
``--module out/wlan/reliefnt/drivers/net/iwl9000/iwl9000.ko``。
测试会先执行八轮真实模块加载、重复加载检查及卸载，再执行无线回归。
该模块检查覆盖无匹配硬件时的符号解析、注册及回收。

桌面测试使用独立的内存根文件系统与 QEMU 进程，验证托盘、扫描、拒绝、
超时、关联、自动 DHCP、绑定无线接口的 TCP 回显、断开和窗口管理器重启，
并在输出目录保存串口日志、真实屏幕截图与传输计数。
QEMU 结果覆盖虚拟设备及桌面集成。

为桌面测试增加 ``--secure-ui`` 可运行真实 FLTK 密码窗口与 Session 协议，
使用独立的用户态 worker 夹具验证密码遮罩、长度校验、取消、失败提示、
连接期间的列表刷新和 WPA2/WPA3 过渡策略。夹具的连接状态使用确定性回复，
验证范围为图形控件和用户态协议。
