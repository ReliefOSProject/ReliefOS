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
