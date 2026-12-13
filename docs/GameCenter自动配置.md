# GameCenter 自动配置

## 使用

标题栏齿轮位于最小化按钮左侧，两者之间留有间距。点击后打开无暗色背景蒙板的设置弹窗，勾选框文字为“执行自动配置功能”。该设置默认勾选，复用现有 QSettings 用户配置 `AutoPy/GameCenterControl`，键名为 `startup/autoConfigureGameCenter`，每次修改立即同步保存。

勾选后点击“启动服务端”：路径检查和修正通过后，先打开 GameCenter 并等待控制台就绪，再完成配置向导，最后在同一 PID 的控制台启动游戏服务器并验证 M2 初始化。配置失败则本次启动失败，不继续点击启动游戏服务器。取消勾选时直接使用原有启停流程，不执行启动前或启动后的自动配置。启动时固定本次设置值，异步启动期间界面不允许修改设置。

“启动游戏”页面在“启动服务端”按钮右侧显示独立的自动配置状态，包含进行中、成功和失败；悬停可查看完整返回信息。界面不再提供单独的测试按钮。导航顺序为启动游戏、环境安装、客户端补丁、路径替换功能、假人配置，独立的版本启动页已移除，版本客户端仍由启动游戏页的“启动客户端”生成并启动。

执行顺序：基本设置、登录前置服务器、角色前置服务器、数据引擎前置服务器、帐号登录服务器、数据库服务器、游戏日志服务器、反/防外挂数据引擎，各点一次“下一步”；第九步保存配置，然后依次确认“确定”“是”“确定”。兼容“登陆/登录”“帐号/账号”“保持/保存”等文字。读取当前字段原样提交，不主动填写或改写字段。

## 文件与隔离

- `tools/Configure-BlueGameCenter.ps1`：独立的 Windows PowerShell 5.1 脚本，使用 Win32/UI Automation，根据完整路径和 PID 操作已运行实例；不含服务端启停逻辑。
- `GameCenterConfigurator.h/.cpp`：独立 QObject，负责资源脚本释放、异步调用、严格 JSON 结果校验、状态及日志。
- `GameControllerConfiguration.cpp`：持久化设置、启动前配置的顺序编排、配置完成后的引擎启动和手动测试入口。
- `gamecontroller.cpp`：启动入口固定本次设置值，保留原有路径预检及结果呈现；最终启动结果只在配置和 M2 初始化均完成后报告。
- `ServerManager.h/.cpp`、`tools/Control-BlueGameCenter.ps1`：复用原有控制台定位、打开与启停实现，增加只打开控制台的模式和已配置 PID 的交接；原有直接启动与停止入口保留。
- `SettingsPopup.qml`、`icons/settings.svg`、`main.qml`：齿轮按钮、无暗色蒙板弹窗和持久化勾选框。
- `GameStartPage.qml`：启动服务端按钮旁同时显示服务端启动状态和自动配置状态。
- `AutoPySources.pri`、`qml.qrc`：登记新代码与内嵌脚本，部署时无需外置 PS1。

配置运行时全局 busy 包含配置模块状态，阻止切换版本或并发启停。独立进程锁防止对同一个 GameCenter 重复配置。按页面标题和按钮文字逐步操作，无固定坐标，不使用 SendKeys；Delphi 分页使用动态识别的分页索引及原生通知。对步骤、按钮、弹窗不匹配或超时返回失败，不重复发送保存或确认动作。

仅打开模式为 `Control-BlueGameCenter.ps1 -Action 1 -OpenOnly`，返回 `verification=controller_ready` 和实际 PID，不点击游戏服务器启动按钮。配置模块以 `-ControllerPid` 核对同一进程，配置成功后以 `-PreparedControllerPid` 启动；这表示该控制台已通过向导重新加载配置，不再因保存更新时间变化而重开控制台。PID 变化会失败，不自动改用另一个实例。

日志：程序目录下 `logs/gamecenter_configuration.log`，包含版本、路径、成功/失败及失败阶段。C++ 默认脚本超时 90 秒、进程超时 105 秒。应在与 GameCenter 相同的用户会话及权限下运行。

## 独立调用

```powershell
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File .\tools\Configure-BlueGameCenter.ps1 -GameCenterPath 'D:\MirServer\GameCenter.exe' -TimeoutSeconds 90
```

stdout 仅一行 ASCII 转义的 JSON。退出码 0 且 `success=true`、`configurationVerified=true`、`verification=wizard_completed`、`completedSteps=9`、`confirmedDialogs=3` 才表示配置序列完成。退出码 2 是输入错误，3 是执行/界面错误，4 是超时。`stage` 和 `message` 指明失败位置。这里验证的是配置向导及弹窗流程完成，未验证游戏业务健康。

## 验证

Qt 5.15.2 / MSVC 64 位构建主程序与集成验收工程。专项用例：

```powershell
.\tests\Test-GameCenterConfiguration.ps1 -IntegrationExecutable '<构建目录>\release\AutoPyIntegration.exe'
AutoPyIntegration.exe --configuration-ui
AutoPyIntegration.exe --server-preflight
AutoPyIntegration.exe --startup-settings
AutoPyIntegration.exe --startup-sequence-fixture '<专用测试窗口EXE>'
```

窗口用例使用独立编译的 WinForms EXE，覆盖完整流程、末页重新测试、异步页面切换、禁用按钮、错误步骤、保存失败、确认顺序错误、缺少最后弹窗、已有无关弹窗、目标未运行和 C++ 内嵌脚本调用。追踪记录验证每个“下一步”和“保存”只执行一次，错误弹窗未被误确认。启动预检用例检查启动失败时不会触发配置。

重复手动测试曾暴露分页切换竞态：全窗口分批读取控件文字，会将切换中的旧页、新页同时计为当前步骤。现已改为识别原生分页容器，等待唯一页面的句柄与步骤稳定后，再只查找该页按钮。临时重叠会等待恢复；持续重叠仍超时退出并输出候选页，不会盲目点击。隔离测试改为九个持久分页及各自按钮，新增临时重叠、持续重叠、历史文本干扰和同实例连续执行三次的验证。详见 [分页竞态修复记录](GameCenter分页竞态修复-20261210.md)。

2026-12-10 的历史真实联合验收采用启动后配置，记录见 [真实联合验收记录](GameCenter真实联合验收-20261210.md)。当前流程已调整为可选的启动前配置；顺序用例检查全部三次确认先于 M2 启动、保存后 PID 不变、取消勾选不进入向导、配置失败不会启动 M2，以及运行中的设置变更只影响下次启动。设置用例通过独立子进程检查两种勾选状态均能跨进程保存；完整界面用例检查齿轮间距、勾选框即时保存和弹窗打开前后背景像素相同。

`ServerIdInstallPage.qml` 的高度绑定循环已修复：外层使用 Column 排列自然高度的设置区和独立计算高度的日志区，避免 ColumnLayout 分配高度与 implicitHeight 相互依赖。完整 QML 页面按钮验收及环境安装页的三种窗口尺寸、长日志滚动测试均通过，“无 QML 警告”断言通过。
