==========
测试与验收
==========

执行入口
========

从主仓根执行本机回归，临时文件放在项目输出目录::

    mkdir -p out/tmp
    TMPDIR="$PWD/out/tmp" make -j"$(nproc)" test
    TMPDIR="$PWD/out/tmp" make test-ci-kernel

``make test`` 覆盖构建契约和桌面程序。``test-ci-kernel`` 委托内核测试并
检查模块、引导载荷和 dracut 产物。各套件顺序运行，内部的递归 Make 共用
jobserver，并记录每套耗时。CI 的宿主依赖见 ``.github/CI.md``。

仓库边界
========

ReliefOS 持有应用、运行库、打包、安装器、镜像和完整系统集成测试。
内核测试和原生 ABI 探针由 ReliefNT 持有，主仓通过内核 Make 入口或实际
探针源码运行集成检查。``tools/test_test_ownership.py`` 检查测试归属。

签名、安装 ISO、磁盘启动与内核滚动升级使用 ``tests/integration/arch-*``
的实际脚本。``tools/test_arch_systemd_qemu.py`` 通过只读夹具磁盘和私有
overlay 运行来宾检查，默认保留串口与结果。

运行证据
========

QEMU 测试使用私有磁盘，保留源镜像与注入载荷摘要、完整串口、返回码、
独立读回，图形回归按需保留截图。界面出现不等于交互成功；编译成功不等于镜像含有新文件。
Installer 还须覆盖安装后的无 ISO 启动；VT、权限、错误路径分别检查。
QEMU 的 VMware 显卡型号不能替代 VMware 真实运行证明。
现有失败见 :doc:`../admin-guide/limitations`；不重生成 golden 掩盖差异。

Xorg 渲染回归
=============

``tools/tests/xorg_render_runtime_probe.c`` 是在隔离 X server 上运行的维护
探针，不安装到产品镜像。它使用 POSIX C 和 Xlib。可在具备 C 编译器、X11
开发头及库的 ReliefOS 来宾内编译并运行::

    cc -std=c11 -O2 -Wall -Wextra -Werror xorg_render_runtime_probe.c \
        -lX11 -o xorg-render-probe
    DISPLAY=:0 ./xorg-render-probe --wait-wm
    DISPLAY=:0 ./xorg-render-probe --repeat 3
    DISPLAY=:0 ./xorg-render-probe --offscreen --repeat 25

``--wait`` 只验证可连接 X server；``--wait-wm`` 等待窗口管理器发布
``_NET_SUPPORTING_WM_CHECK`` 并检查目标窗口回指自身，拒绝失效属性；两者都
不能替代绘制测试。普通模式检查同步
矩形绘制、批量绘制、重叠滚动、窗口移动和 Pixmap 创建/复制/销毁；关键
阶段以 XGetImage 验证像素。X 错误、错误像素和分配失败均使探针失败。
独立 heartbeat 进程每两秒输出时间，供外部超时监视器检查系统是否仍响应。

探针的窗口使用 override_redirect，窗口移动不等于验证 IceWM 鼠标拖动。
普通模式要求窗口无遮挡；XGetImage 不保证返回被遮挡且无 backing store 的
窗口区域内容，见 `Xlib 图像读回约定 <https://www.x.org/releases/X11R7.6/doc/libX11/specs/libX11/libX11.html>`_。
与其他桌面应用并发时，使用 ``--offscreen`` 在独占 Pixmap 上
绘制和校验，并复制首尾画面到窗口，避免把遮挡/Expose 当作绘制错误。
同步绘制包含 X11 往返开销；批量绘制包含末尾读回，不能将它们解释为纯
GPU 吞吐量。计时只用于诊断，返回零也不表示达到了某个性能门槛。

比较性能时使用相同探针、桌面配置、分辨率、vCPU 和内存，等待 IceWM
就绪后重复采样，顺序运行各台 VM。软件对照使用 modesetting 的
``AccelMethod none``，加速对照使用 ``AccelMethod glamor``；从 Xorg 日志
确认 glamor 状态，并记录实际 renderer。记录内核和探针摘要、完整串口、返回码与每轮
耗时；不能把启动期间加载字体/库的耗时直接当作稳定渲染性能。

全量 syscall-trace 会向串口输出大量日志，显著扰动测试，应仅用于定性
定位；其结果不能进入性能对照。超时、探针失败、Xorg 退出和 Kernel Panic
要分别记录。稳定性测试应另行叠加桌面应用、CPU/内存压力与重复启动，
并保留 panic 的 Reason、RIP 和调用栈；短时无崩溃不构成永久稳定性保证。
