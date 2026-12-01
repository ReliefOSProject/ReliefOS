# 构建规则

## 构建入口

根 `Makefile` 是生产入口。自研 C、C++、汇编和宿主工具使用锁定的 Linux 6.12
Kbuild/Kconfig，原版文件及许可证由 `scripts/kbuild-source.json` 校验。
扩展放在项目专用 `scripts/Makefile.*` 与目录 `Kbuild`，保留 `.cmd`、fixdep 和 jobserver。
第三方沿用上游构建边界，项目工具需求由实际启用的组件决定。

禁止修改原版构建引擎绕过规则、增加平行自研编译链、调用旧 Python 构建引擎，
或让自研生产链执行 Python、Meson、Ninja。现存非生产测试、维护工具与上游参考代码
可使用 Python，Sphinx 用于独立文档与 Pages 目标。详见[构建手册](../Documentation/kbuild/building.rst)。

常用入口如下。

```sh
make help
make doctor
make fetch
make defconfig
make menuconfig
make olddefconfig
make -j8 all
make O=out/debug PROFILE=debug -j8 kernel
make V=1 image-vmdk
make --trace userland
make -n installer
make test
make test-long
make test-legacy
make test-smoke
```

## 配置、依赖与产物

- 默认 `O=out/<arch>/<profile>`，支持 `ARCH=x86_64`、`PROFILE=release|debug`。
  目标工具通过 `CC/CXX/LD/AR` 显式指定，`HOSTCC` 独立。
- `O/.config` 是当前配置，受跟踪输入包括 `Kconfig`、`Kconfig.components` 和
  `configs/components.toml`。区分 BUILD、IMAGE、ENTRY，required 组件保持启用。
  SDK/API 字段是兼容元数据，SDK 内容由真实产品清单决定，组件变动同步 Kconfig 和 fixture。
- 配置和版本头由原版 Kconfig 写入 `O/include/`，生产构建保持源码树只读。
  `SOURCE_DATE_EPOCH` 默认来自提交时间，禁止用当前时钟、随机 UUID 或自增版本破坏可重现性。
- 下载放在显式 `fetch` 阶段，身份来自依赖锁。生产构建消费已校验缓存。
- 每个自研代码目录在本地 Kbuild 显式列出对象和直接子目录，增删源码同步清单。
  源码、头文件、参数、清单和多输出成员缺失均需正确触发重建。
- 目录 stage 使用完整成员清单，在临时树完成并校验后发布。产物存在性需实际检查。
- 同一 `O` 的真实构建互斥，禁止伪造 `RELIEFOS_BUILD_OWNER`。不同 `O` 可并行。
  `-n/-q` 保持配置不变，首次预览应用或产品前完成 `defconfig`、`config-sync`。
- 现有 `all` 集成 kernel、userland、runtime、sdk、apk-repo、image-vmdk、iso、installer，
  `release` 加本地 rpr-pages。迁移这些入口时同步调用方，run 系列目标只运行对应产物。
- SDK 用随包 C 编译器完成真实编译/链接，覆盖路径含空格的重定位及静态、动态程序。
- 现有 APK 路径保留上游数据库、签名、依赖和文件所有权，world 请求避免精确锁版本。
  更新保留已安装包和本地配置，正式包版本递增。现有 APK 版本代际为 1，兼容旧
  `0.time_ns` 升级，脏内容哈希本身无法表示版本先后。新包管理路径按获批迁移方案实现。
- `clean/distclean` 只清理带所有权标记的 `O`，拒绝 symlink、源码根及不明目录，保留缓存。
  用户旧 `build/`、`buildsystem/cache/`、`buildsystem/deps/`、ISO、VMDK 的清理需明确授权。
