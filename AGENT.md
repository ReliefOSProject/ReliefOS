# ReliefOS Agent Guide

本文件适用于 ReliefOS 仓库。用户明确指令优先，源码路径均相对仓库根目录。
开始相关修改前，按下表读取详细规则，跨领域任务同时读取相关文档。

## 核心约定

- 修改前检查 `git status --short`、相关差异、真实源码和构建调用链，保留已有工作。
- 按请求范围实施，优先选择成本低、可回退且能提供证据的步骤，找到根因后修复。
- 分支、提交、推送、PR、删除数据、覆盖镜像、格式化和停止用户进程均须核对授权与精确目标。
- 遵守适用的 Linux ABI、POSIX 和上游许可证，保持接口语义与兼容性。
- 内核实现、测试和手册归 `kernel/reliefnt/`，主仓负责用户态、产品构建和系统集成。
- 自研源码使用目录级 Kbuild，构建与生成文件写入所选 `O`。
- 按风险执行最小充分验证，修改后运行 `git diff --check`。
- 分别报告源码检查、修改、编译、打包、QEMU 和 VMware 运行证据。VMware 验证未完成时必须明示。
- 日志保留阶段、错误码和状态，保护密码、令牌、Cookie、私钥与请求体。
- 默认使用简体中文交付，先给结果，再说明关键改动、验证和会影响判断的限制。
- 严禁只在worktree工作而抛弃主工作区，非必要不用worktree,如果要用，在worktree工作完后必须同步到主工作区

## 按任务读取

| 任务 | 规则 |
| --- | --- |
| 架构、目录归属、ABI、运行库、SDK、第三方移植 | [架构与接口](.agents/architecture.md) |
| Kbuild、Kconfig、依赖、staging、镜像、清理 | [构建规则](.agents/build.md) |
| FLTK/X11、主题、输入、存储、网络与 TLS | [桌面与 I/O](.agents/desktop-and-io.md) |
| 测试、QEMU、注释、文档和问题诊断 | [开发与验证](.agents/development.md) |
| 子模块、提交、CI、版本与 Release | [Git 与发布](.agents/git-and-release.md) |
| ReliefNT 内核开发 | [内核仓规则](kernel/reliefnt/AGENT.md) |

## 迁移分支

`rewrite/new-os` 正在迁移到 glibc、pacman/AUR/paru、systemd、类 Arch merged-usr
及在线 RPR 滚动更新。旧构建路径按迁移阶段处理，功能完成状态以实际代码和验证为准。
