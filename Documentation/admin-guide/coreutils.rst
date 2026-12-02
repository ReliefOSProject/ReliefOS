=================
GNU 基础命令
=================

ReliefOS 从 Arch 官方仓库安装 GNU coreutils、Bash 和 util-linux。
``/bin``、``/sbin`` 和 ``/usr/sbin`` 都指向 ``/usr/bin``，软件包在该目录拥有命令文件。
Linux 设备和文件系统工具随各自的官方软件包更新。

可以在终端查询可执行文件的位置和包归属::

    command -v ls
    /usr/bin/ls --version
    pacman -Qo /usr/bin/ls /usr/bin/cat
    pacman -Q coreutils bash util-linux

自定义脚本使用相应命令的帮助或手册确认选项。
交互式 Bash 的别名由系统和用户配置，脚本需要外部命令时可使用其绝对路径。
有关软件包查询和滚动更新，见 :doc:`packages`。
