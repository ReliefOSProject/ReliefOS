================
应用沙箱
================

启动应用
====================

``reliefos-sandbox`` 通过 Linux user、PID、mount、IPC、UTS 和 network namespace、Landlock ABI 3 与 seccomp 限制一个命令及其后代。IceWM、XFCE、控制台和安装环境均安装 ``reliefos-sandbox`` 软件包。

以普通用户运行。命令必须能从沙箱内的 ``/usr/bin`` 或显式授权路径执行。最小调用如下。

.. code-block:: sh

    reliefos-sandbox -- /usr/bin/sh

接口支持重复的 ``--ro PATH`` 和 ``--rw PATH``、``--network``、``--chdir PATH``，以及以 ``--`` 分隔的命令和参数。初始工作目录为 ``/home/sandbox``。

显式授权数据
====================

授权路径必须已存在。启动器解析真实绝对路径，将文件或目录以非递归 bind mount 放到同一绝对位置。目录内独立的子挂载由调用方逐个授权。下面将输入目录设为只读，并允许写入输出目录。

.. code-block:: sh

    mkdir -p "$HOME/sandbox-input" "$HOME/sandbox-output"
    reliefos-sandbox --ro "$HOME/sandbox-input" --rw "$HOME/sandbox-output" -- /usr/bin/sh

重复授权、父子重叠授权和保留的系统路径会使启动失败。文件授权保持 inode 身份，替换文件名需要授权其父目录。符号链接按真实目标和实际挂载祖先检查。

默认隔离
====================

私有 tmpfs 根提供只读的 ``/usr``、运行所需的少量 ``/etc`` 配置、``null``、``zero``、``random`` 和 ``urandom`` 字符设备，以及私有的 ``/tmp``、``/dev/shm``、``/run`` 和 ``/home/sandbox``。退出后私有数据随挂载释放。

应用在私有 PID namespace 中运行。PID 1 转发终止信号、回收后代并保留应用退出状态。只读 procfs 采用该 PID namespace 的视图。所有 capability 集合被清空，设置 ``no_new_privs`` 并清理环境变量和额外文件描述符。标准输入、输出和错误保留调用方显式传入的文件或终端能力。

默认使用独立 network namespace。``--network`` 显式共享调用方的网络，包括其网络 namespace 内的服务和抽象 Unix socket。X11、会话 D-Bus、音频 socket 和宿主主目录需要调用方按应用需求授权对应路径。

seccomp 检查 x86_64 架构，限制挂载、namespace 创建、跨进程内存访问、ptrace、内核模块和其他特权接口。普通 fork、线程、文件 I/O 和 POSIX 共享内存沿用 Linux ABI。``clone3`` 返回 ``ENOSYS``，供 libc 使用 ``clone`` 回退。

错误与运行约束
====================

隔离配置失败返回 125，并在标准错误中报告失败操作和 errno。应用正常退出时透传退出码，被信号终止时返回 128 加信号编号。内核必须启用 ``CONFIG_SECURITY_LANDLOCK``，并支持启动器使用的 namespace、seccomp 与 capability 接口。

可写授权目录与宿主共享数据。只读授权通过挂载标志执行写保护。Landlock ABI 3 的权限范围与兼容行为见 ReliefNT 的用户态 ABI 手册。CPU、内存、进程数和磁盘容量配额由运行环境配置。

监控进程被 ``SIGKILL`` 终止后，内核会终止私有 PID namespace 中的后代。宿主 ``/tmp`` 中可能留下以 ``reliefos-sandbox-<pid>-`` 开头的空挂载点目录，可在确认应用退出后用 ``rmdir`` 删除。

软件包下载
====================

系统的 pacman 配置启用 libalpm 的原生 Landlock 和 seccomp 沙箱。下载进程降权为 ``alpm`` 用户，只允许写入指定下载目录。安装器与在线系统使用相同的启用策略，签名验证继续由 pacman 信任数据库和 ``SigLevel`` 执行。
