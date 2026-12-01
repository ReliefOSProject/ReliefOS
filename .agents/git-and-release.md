# Git、CI 与发布

## Git 与子模块

- 以用户明确授权的范围创建分支、提交、推送或 PR。提交前检查 `git status --short` 和
  `git diff --check`，只暂存本任务文件，保留已有工作。丢弃改动或强制操作需明确授权。
- 产物、缓存、密钥和无关内容排除提交，包括 `out/`、`build/`、`.zcode/`、`result/`
  及作为 ELF 产物的 `tools/dependencies.py`。
- 内核变更在 `kernel/reliefnt/` 所属仓库完成，先推送内核提交，再由主仓更新并推送 gitlink。
  首次使用初始化递归子模块，依赖通过子仓 `make fetch` 获取，缓存排除提交。
- 子模块 detached HEAD 是正常状态，保持用户选择的分支或提交。源码变更在对应上游或分叉
  仓库提交，父仓仅登记 gitlink。
- `rpr-pages/release` 要求子仓 clean 且 HEAD 与 gitlink 一致，开发 `all/kernel` 允许 dirty。

## CI

`.github/workflows/` 必须能从干净 checkout 和递归子模块构建。依赖、Kconfig、组件、
目标、SDK、Installer、第三方适配或产物布局变更时检查 CI 调用链。
Linux CI 与 QEMU、VMware 交互各自报告验证结果。

## 版本与 Release

发布前读取并遵循[发布规范](../Documentation/process/releasing.rst)。

- 更新范围为 `(上一版本号提交, 本次版本号提交]`，使用精确提交区间统计有效变更。
- ReliefOS 说明只记录主仓变更，排除 ReliefNT 实现与纯 gitlink 更新。
  ReliefNT 只记录内核仓变更。两份说明章节格式一致、正文独立，合并重复项，
  排除已撤销功能、计划和机械版本号条目。
- 说明包括更新内容、破坏性更新判断、更新与迁移注意事项、开发者提示，
  归档到 `Documentation/releases/<版本>.rst`。
- 先推内核版本提交，再更新父仓 gitlink。标签与 GitHub Release 固定到各自精确版本提交，
  用 `gh` 和审阅过的正文文件发布，随后回读核对。重写标签、Release 或合并分支需明确授权。
- `/etc/os-release` 的 `VERSION_ID` 与主仓版本一致，保留品牌显示规则。预发布标记 prerelease。
- 发布检查 VMDK、普通 ISO、Installer ISO、SDK、API 包、校验和与第三方归属，
  实际组件由当前 profile 决定。二进制按用户明确要求从本版本重建，附校验和，禁止上传旧产物。
