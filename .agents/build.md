# 构建规则

根 `Makefile` 是生产入口。自研 C、C++、汇编和宿主工具使用锁定的 Linux 6.12
Kbuild/Kconfig。`scripts/kbuild-source.json` 记录原版文件与许可证。项目扩展放在
专用 Makefile 与目录级 Kbuild，保留 .cmd、fixdep 和 jobserver。

在 x86_64 Linux 宿主上用本地 Docker 准备隔离的 Arch/glibc 构建根。常用入口为
`make doctor`、`make fetch`、`make build`、`make rpr-testing`、`make rootfs`、
`make image-vmdk` 和 `make installer`。`make all` 完成签名和镜像装配。
已有产品通过 `make run-only` 或 `make run-installer` 启动。详见
[构建手册](../Documentation/kbuild/building.rst)。

- 默认产品输出为 `out/arch-root/<arch>/<profile>`，支持 `ARCH=x86_64`、
  `PROFILE=release|debug`。原生 Kbuild 测试使用单独的输出树。
- `fetch` 准备官方构建根与锁定源码。离线 `build` 使用固定输入，不能隐式联网。
  Arch 软件包通过标准 PKGBUILD 打包。官方依赖来自签名的 Arch 仓库。
- 自有应用遵循 `tools/build/arch-applications.list` 的包与配置清单。
  开发头与共享库由 `libreliefos` 包提供，明确链接直接使用的共享库。
- 同一 `O` 的实际构建互斥，不同 `O` 可并行。构建不写源码树。
  `clean/distclean` 只清带所有权标记的输出，保留共享缓存。
- `SOURCE_DATE_EPOCH` 默认取主仓提交时间；内核编译、导出及实体包的
  `KERNEL_SOURCE_DATE_EPOCH` 默认取 ReliefNT 提交时间。发布使用递增包序号和已签名快照。
  检查包的归属、内容、权限、依赖和失败清理。内核模块使用版本化目录。
- 原生宿主回归使用 `make test`，内核独立验证委托 ReliefNT。
  签名仓库、启动、安装和升级检查使用 `tests/integration/` 与 CI 的实际流程。
