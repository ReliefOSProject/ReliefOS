# 架构与接口

## 运行时与仓库边界

ReliefOS 面向 x86_64，支持 Legacy BIOS 与 UEFI。应用运行在 Ring 3，内核和
可加载模块运行在 Ring 0。GRUB 直接引导带 Multiboot2 头的 `kernel.sys`，
initramfs 加载根设备与文件系统模块后通过 `switch_root` 进入系统，再启动服务与桌面。
现有构建仍包含 musl、APK、BusyBox init 和 OpenRC 路径，按 `rewrite/new-os`
获批方案逐项迁移到 glibc、pacman 和 systemd，并分别验证。

| 路径 | 职责 |
| --- | --- |
| `boot/` | GRUB 配置与 BIOS/UEFI 引导资源，模块来自锁定源码。 |
| `kernel/reliefnt/` | ReliefNT 子仓，持有内核核心、驱动、UAPI、内核测试和手册。 |
| `userland/runtime/` | 用户态运行库、syscall 包装、字体、网络/HTTP/TLS、PTY 等公共实现。 |
| `userland/apps/` | 系统与桌面应用，图形前端使用 FLTK/X11。 |
| `userland/busybox/` 等端口目录 | 第三方适配层与构建输入。 |
| `include/reliefos/` | 公共 C ABI，旧 `include/leonos/` 转发头保持兼容。 |
| `system/` | staging 配置、资源与默认内容。 |
| `configs/` | 组件清单、build profile 与默认配置。 |
| `scripts/reliefos/`、`tools/host/`、`tools/build/` | 产品集成、宿主 C 工具和上游构建适配器。 |
| `Documentation/` | ReliefOS 用户态与系统集成手册。 |
| `third_party/` | `.gitmodules` 登记的上游子模块。 |
| `out/`、`build/` | 可再生产物，手写源码保留在受跟踪源码目录。 |

安装器运行时、安装载荷和安装后的系统分别检查。现有载荷入口为 `/install/esp`、
`/install/root` 和 `/install/root-console`。默认 GPT 布局包括 BIOS Boot、FAT32 ESP
和根分区，按引导选择创建 BIOS Boot，所有引导组合保留 ESP。新安装默认安装两种
loader，允许分别取消。分区前确认选项，返回修改选项保持磁盘数据，系统更新保留分区。
具体布局与引导身份见[安装手册](../Documentation/admin-guide/installation.rst)。

## 特权与模块

- 用户态经 Linux 编号的 x86_64 `syscall` ABI 进入内核，寄存器为
  `rax/rdi/rsi/rdx/r10/r8/r9`，错误返回负 `errno`，未知调用返回 `-ENOSYS`。
- 内核负责用户指针与长度校验、页表、进程资源、硬件及最终授权。
- 内核子系统分别归属子仓的 `kernel/`、`lib/`、`mm/`、`net/`、`fs/`、`block/`、
  `sound/` 和 `drivers/`。defconfig 默认内置生产组件，独立生命周期组件可用 tristate
  编译为针对同一 ReliefNT ABI 的 ELF `.ko`。必要的调度、内存与 VFS 核心保持内置。
- 模块注册、回调、IRQ/DMA、OFD/VMA 保留实现 owner，真实引用排空后释放代码。
  保持现有 syscall/ioctl 边界，禁止恢复旧 `.drv` 协议、私有窗口服务器、窗口 IPC、
  UI 传输兼容层和按可执行文件 GID 授予服务身份的旧逻辑。
- 图形应用通过 X11 连接 Xorg，由所选桌面管理窗口。来宾路径采用 Unix 根目录语义，
  源码路径与 staging 后的安装路径分别核对，相关约定见[文件系统契约](../Documentation/userspace-api/filesystem.rst)。

## 公共 ABI 与 SDK

新增或修改 syscall、ioctl、公共结构、输入/网络 API 或 UI 库接口时，逐项检查
公共定义、内核实现及错误路径、运行库声明与包装、真实消费者、测试、头文件导出、
SDK 装配及许可证和专题文档。接口归属见[ABI 手册](../Documentation/userspace-api/abi.rst)。

- 公共定义位于 `include/reliefos/`，运行库位于 `userland/runtime/include/` 与 `src/`。
- 使用定宽类型，校验指针、容量、长度、枚举和版本，记录权限与返回值。
  公开数据禁止泄漏内核指针或私有对象，结构扩展兼容旧调用方的大小与行为。
- SDK 与用户态消费 `configs/header-export.list` 和 `headers_install` 的真实导出结果，
  通过 `tools/test_header_export.py` 检查，禁止维护手工 ABI 镜像副本。
- 核对当前 SDK 的装配目标、包归属和许可证。现有 musl SDK 归档为
  `packages/reliefos-musl-sdk.tar.gz`，迁移时同步替换其生产者和消费者。

## 第三方移植

- 检查实际上游源码、适配层、启动代码、libc/分配器依赖、ELF、staging 和运行路径。
  现有 musl/mimalloc 依赖按迁移阶段处理，每项移植需有实际运行证据。
- 新增软件同步构建脚本、组件清单、安装路径、所需桌面入口、许可证、归属、
  公开的 SDK/API 包及文档。第三方源码修改先提交到其所属仓库，再更新 gitlink。
- 安装包检查元数据、内容、目标路径、部分写入、失败清理、启动/自启动授权和安装后运行。
