================
账户与管理员权限
================

日常身份
========

使用普通账户登录，需要时在终端通过 ``sudo`` 提权。默认策略允许 ``wheel`` 组成员
以 root 或其他账户身份运行任意命令，认证使用调用者自己的密码。
系统使用 Arch 提供的 PAM、shadow 和标准用户组资料。systemd-logind 管理图形会话及设备访问。
密码不得出现在命令行、环境、串口或调试日志中。

安装后的账户
============

安装器按向导中的设置创建普通账户和 root 账户，将普通账户加入 ``wheel`` 组，
并使用 yescrypt 把密码保存到 ``/etc/shadow``。
开发镜像的自动测试可以在临时副本中创建测试账户。

默认规则由 ``reliefos-filesystem`` 软件包安装到 ``/etc/sudoers.d/reliefos-pacman``。
如果软件包更新了这条规则，而本地也修改过该文件，pacman 会保留本地配置，
并将有差异的新规则保存为 ``reliefos-pacman.pacnew``。

授权边界
========

普通文件访问由内核检查 DAC 权限及描述符模式。重读分区表要求 CAP_SYS_ADMIN。
Diskmgr、文件管理器和 ReliefPackages 使用 polkit 授权需要管理员权限的操作。
详见 :doc:`../applications/diskmgr`。

操作权限矩阵
============

* 普通文件或块设备打开：按当前 UID、主组、补充组及节点模式进行 DAC 检查。
* 已打开描述符读写：继续要求匹配的访问模式；O_PATH 不授予读写能力。
* root 的可写块描述符：允许标准原始写入。
* BLKRRPART：另检查 CAP_SYS_ADMIN；仅有可写 fd 不足以重读分区表。
* Diskmgr 提权：polkit 授权后由专用辅助程序执行磁盘操作，图形窗口以普通账户运行。

图形授权提示由桌面会话的 polkit 认证代理显示。控制台登录和 sudo 使用系统 PAM 配置。
