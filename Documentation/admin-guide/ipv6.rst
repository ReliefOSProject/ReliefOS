==========
IPv6 网络
==========

系统支持 IPv4/IPv6 双栈。启用的以太网接口自动生成链路本地地址，并通过
重复地址检测和路由器通告配置 SLAAC 地址、前缀路由及默认路由。所在网络必须
实际提供 IPv6；没有路由器通告时不会伪造可连接公网的 IPv6 地址。

查看与配置
==========

可以使用未修改的标准用户态工具查看和临时配置地址：

.. code-block:: sh

   ip -6 addr show
   ip -6 route show
   ping -6 -c 3 ::1
   ping -6 -c 3 fe80::1%eth0
   ip -6 addr add 2001:db8:1::20/64 dev eth0
   ip -6 route add default via fe80::1 dev eth0

``2001:db8::/32`` 是文档示例地址，实际使用时换成网络分配的地址。
链路本地目标必须带接口区域；也可以使用工具提供的接口参数。
地址和路由变更需要 root 或相应的 ``CAP_NET_ADMIN``。raw ICMPv6 socket
需要 ``CAP_NET_RAW``。临时配置不修改持久化的 IPv4 profile。

DNS 自动配置
============

systemd-networkd 从 IPv6 路由器通告接收 RDNSS 服务器与搜索域，
systemd-resolved 按接口解析域名。默认物理有线配置开启 DHCP 和
``IPv6AcceptRA=yes``。为接口显式配置 DNS 时，Network Controller
会关闭从 DHCP 和 RA 获取的 DNS。关闭图形界面后，服务继续运行。

.. code-block:: sh

   networkctl status eth0
   resolvectl status
   resolvectl query example.org
   journalctl -u systemd-networkd -b

``/etc/resolv.conf`` 指向 resolved 的运行时 stub 配置。可以通过
``resolvectl status`` 看到每个接口的实际 DNS 服务器。

排查时分别检查链路、地址、路由、数值地址连通性与 DNS；能 Ping 通不等于
DNS 或 TLS 已成功。实现和 Linux ABI 的边界见 ReliefNT 仓库的
``Documentation/userspace-api/ipv6.rst``。
