# GameCenter 真实保存与启停联合验收

2026-12-10，Asia/Shanghai。用户指定以界面所选的“璀璨合击”（版本 ID `cuican`）作为验收目标。本轮完整联合验收通过，验收进程退出码为 0。

## 目标与执行入口

- GameCenter：`F:\qt6.0\AutoPy\debug\cqbb\ccOffline\MirServer\GameCenter.exe`。
- M2：同目录下 `Mir200\M2Server.exe`。
- 使用最新构建的 `AutoPyIntegration.exe` 临时复制为 AutoPy 程序目录下的 `AutoPyAcceptanceTest.exe`，调用 `--server cuican`。
- 该入口直接调用真实 `GameController::startGameCenter()`，经过原有路径预检、ServerManager 和 M2 初始化验证，再由生产代码的启动成功回调自动触发 GameCenterConfigurator。配置期间没有调用手动测试按钮或另行点击保存。
- 配置完成后检查启动成功状态仍保留、busy 已释放，且对应路径的 M2 仍存活；随后调用真实 `GameController::stopGameCenter()`，检查 M2 退出。

## 实际结果

1. 21:07:40 开始启动所选版本。
2. 21:07:56 原启停模块确认 M2 初始化成功并稳定存活，报告启动成功；独立配置模块自动开始。
3. 21:08:01 独立配置模块报告九步配置及三次弹窗确认完成。C++ 严格校验完整路径、控制台 PID、`completedSteps=9`、`confirmedDialogs=3`、`configurationVerified=true` 和 `verification=wizard_completed` 后才报告成功。
4. 验收断言确认配置后 `startStatus=2`，M2 属于所选版本目录且仍在运行，busy 已释放。
5. 21:08:01 开始调用原关闭功能；21:08:11 确认对应 M2 已退出，关闭状态成功，busy 已释放。
6. 最终 GameCenter（PID 624）保留运行，返回“服务端控制”页，按钮为“启动游戏服务器”，未遗留本次配置的确认弹窗。

验收输出中的核心断言全部通过：

```text
PASS real startup completes with matching configuration
PASS successful startup automatically completes real wizard configuration and preserves startup success
PASS running M2 belongs to the selected version directory
PASS real shutdown confirms engine exit and unlocks the interface
ExitCode=0
```

## 证据与备份

- 验收证据目录：`F:\qt6.0\AutoPy\build\real-cuican-20261210-210643`。
- 真实配置备份：`F:\qt6.0\AutoPy\debug\cqbb\ccOffline\MirServer\.codex-backups\autopy-configuration-acceptance-20261210-210643`，共 63 个配置或相关文本文件。
- `controller-cycle.log`：真实 GameController 联合验收断言。
- `acceptance-result.json`：通过状态、各项断言、最终进程、代码及验收程序 SHA-256。
- `server.log`、`gamecenter_configuration.log`：原启停与独立配置的 UTF-8 操作日志副本。
- `before-manifest.json`、`after-manifest.json`：配置前后 SHA-256 和时间戳。
- `configuration-review.json`：发生内容变化的 INI 键名，不包含密码等配置值。
- `final-gamecenter.png`：最终窗口截图。
- `regression.log`：新增初始标题适配后的隔离回归，完整流程、重复测试、错误步骤、禁用按钮、错误弹窗和 C++ 内嵌脚本调用全部通过，退出码 0。

本轮内容变化涉及计划时间字段、原生配置保存更新的登录服务器选项和在线 ServerID。服务器根目录、游戏名称和 IP 没有由自动化脚本填写或替换；实际配置写入由 GameCenter/M2 完成。未将原有配置统一转为 UTF-8；变动文件未新增 UTF-8 BOM，GBK 解码未发现替换字符。

## 本轮适配与边界

真实窗口在启动初期使用“服务器控制台”标题。独立配置脚本新增对此标题的识别，仍限定传入 EXE 的完整路径和 PID。`ServerManager.cpp`、`tools/Control-BlueGameCenter.ps1`、`ProcessLauncher.cpp` 均未修改。

`--server` 验收用例现在分别等待启动结果和自动配置完成，检查配置成功不会覆盖启动结果；另新增 `--real-gamecenter-cycle <完整EXE路径> <证据目录>`，用于显式指定真实安装目录的模块联合验证。窗口隔离测试新增“服务器控制台”标题用例。

本轮检查发现一个在本次验收前已存在的 RunGate（PID 33692，父进程为此前的 GameCenter PID 16364）。它不属于本次 GameCenter PID 624 的启动批次；原关闭功能只以对应 M2 退出作为严格成功条件。已向该网关发送一次正常 WM_CLOSE，进程未退出，未强制结束，也未因此修改原启停逻辑。因此，本报告的关闭通过表示对应 M2 及本次启动组件退出，不表示已清理此前遗留的所有网关进程。

先前 D 盘实例的真实独立配置保存通过，但首次启停联合尝试未拉起 M2，后续控制台关闭导致尝试中断。用户随后明确改用璀璨版本；D 盘尝试不计入本轮通过结论，记录保留在 `build/real-gamecenter-20261210-205329`。

本轮验收没有包含真人登录、客户端进入游戏、数据库业务正确性或全网运营健康检查。
