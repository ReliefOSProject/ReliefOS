==================
Service Controller
==================

从系统应用菜单打开 Service Controller，或运行 ``service-controller``。
它通过 ``systemctl`` 查询 systemd 系统服务，显示单元的启动配置与当前运行状态。
选中服务后可查看详细状态，也可通过 ``journalctl`` 读取最近的日志。
日志可见范围遵循当前用户的系统权限。

“启动”“停止”和“重启”改变当前服务状态。“启用”“禁用”调整单元文件
的开机启动配置。修改系统服务时由 systemd 通过 polkit 请求授权，
界面显示命令的实际输出和结果。

从终端查看相同的服务与日志::

    systemctl list-units --all --type=service
    systemctl list-unit-files --type=service
    systemctl status systemd-networkd.service
    journalctl -u systemd-networkd.service -b

服务控制器由 RPR 的 ``reliefos-service-controller`` 包提供。
