# 开发与验证

## 排查和验证

先检查工作树与定向差异，再用 `rg` 或 `git grep` 串起 UI/API、实现、构建和 staging。
用 `make --trace`、`make -n`、`V=1` 确认实际构建路径，按风险选择最小充分验证。
修复定位真实边界、状态机、权限、I/O 和提交路径，保留诊断信息。
禁止以删除 fallback、增加 sleep、关闭校验、无限增大超时、吞错误或硬编码成功掩盖根因。

| 修改类型 | 验证范围 |
| --- | --- |
| 代理规则与普通说明 | 定向检查内容、路径、链接及 `git diff --check`。 |
| 构建脚本、Kconfig、组件清单 | `make test` 和相关目标，确认菜单、同步与目标选择。 |
| 内核、存储、ABI、libc | 受影响目标编译及相关用户态重建，检查头文件、链接与调用链。 |
| 应用、UI、主题、字体 | 受影响应用和 VMDK/ESP 构建，以及 QEMU 可见行为与交互。 |
| VMware 专属显示或驱动 | VMware 启动与实际操作。 |
| Installer | Installer ISO、实际安装和安装后启动。 |
| 网络、TLS | 相关构建及虚拟机真实请求，覆盖传输、验证与 UI 状态。 |
| 安全修复 | 定向回归与适当运行证据，确认触发条件和错误处理。 |

- 每次源码修改完成后运行 `git diff --check`，交付报告实际执行的命令与结果。
- 编译、镜像内容、启动、日志与可见 UI 分别证明，保留平台和硬件验证边界。
  VMware 验证未完成时必须明示。
- 概率性失败记录平台、镜像、网络、步骤和关键日志，再做定向复现以支撑根因。
- QMP Unix socket 放在支持 Unix socket 的数据盘目录，例如
  `/home/xiaobai/Projects/Projects/.reliefos-qmp-<id>.sock`，禁止放在 `/mnt/d/`、`/tmp` 或 tmpfs。
  内核子仓测试的 `TMPDIR` 使用父仓绝对路径下的 `out/tmp`。
- ABI golden 与音频 manifest 的变更依照用户明确决策，禁止用它们掩盖失败。

## 测试归属

内核、驱动、文件系统、内存、调度和 Linux UAPI 的脚本、原生探针及夹具归 ReliefNT
`tools/`、`tools/tests/`、`tests/host/`。主仓持有应用、运行库、SDK、打包、安装器、
镜像和完整系统集成测试，直接消费子仓探针路径。内核宿主套件由子仓 `make test-host`
选择，父仓委托调用。两仓 `tools/test_test_ownership.py` 检查边界，主仓 Shell 测试
禁止断言内核私有源码或头文件的内容和存在性。

## 注释、文档和日志

`kernel/reliefnt/kernel/` 内函数定义和公共声明紧贴 Doxygen 注释，C 与汇编预处理源
使用 `/** ... */`。静态函数至少注释定义，公共声明与实现描述一致。

```c
/**
 * @brief 说明职责、边界与副作用。
 * @param request 说明方向、可空性、所有权及长度或容量。
 * @param out_result 调用方提供的可写结果。
 * @return 成功值、错误和特殊状态。
 */
int subsystem_handle(const struct request *request, struct result *out_result);
```

- `@brief` 描述实际行为，必要时写明用户指针、权限、锁、中断、映射、引用计数或硬件 I/O。
  逐个记录参数，无参数函数省略 `@param`，非 `void` 函数描述返回值，不返回或异步完成需说明时机。
  修改签名、返回约定、所有权、锁或副作用时同步注释，复杂结构、ABI 与算法另作说明。
- 功能、公开 API、构建开关、镜像布局和第三方移植变更同步手册、SDK、示例、许可证与归属。
  已实现接口与计划明确标注。手册采用 `Documentation/` 下的 RST，内核手册归内核仓。
  具体格式见[文档规则](../Documentation/process/documentation.rst)。
- 日志使用稳定前缀，如 `[reliefnt]`，兼容期保留 `[ntclks]`、`[tls]`，记录阶段、返回码和状态。
- 安全审计用简体中文，原始输出临时放 `out/security/`，长期约束写入
  `Documentation/process/security.rst`，说明静态覆盖、PoC/QEMU 验证情况和修复版本依据。
- 用户要求继续或实施时，确认范围后推进。诊断结论以源码和日志为依据，修改依用户授权执行。
