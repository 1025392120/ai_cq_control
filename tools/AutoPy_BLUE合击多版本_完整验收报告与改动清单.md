# AutoPy BLUE 合击多版本开发与验收

## 修改前的工程与根因

AutoPy 使用 C++、Qt 5.15.2、QML 和 qmake。主窗口通过 `QQmlContext` 将 `GameController` 暴露给 QML。原窗口只有“启动游戏”和“假人配置”。服务端目录从用户手工填写和 QSettings 获取，启动、关闭共用内嵌 `Control-BlueGameCenter.ps1`，由脚本匹配控制台、处理按钮和确认框，再读取 M2 进程及初始化结果。原远程登录器固定在程序目录的 `PSERVER/PServer.exe`，实现精确路径重启及短时存活检查。原工程没有共享客户端补丁事务、版本登记或客户端启动入口。

```mermaid
flowchart LR
    UI["原 QML 启动页"] -->|启停| Controller["GameController"]
    Settings["手工填写目录和 QSettings"] --> Controller
    Controller --> PowerShell["内嵌 PowerShell 脚本"]
    PowerShell --> Console["BLUE GameCenter 按钮和确认框"]
    Console --> M2["M2 进程及初始化验证"]
    Controller -->|远程登录器| Legacy["固定的 PSERVER/PServer.exe"]
```

真实包的控制台均为 `GameCenter.exe`，M2 均为 `Mir200/M2Server.exe`，登录器配置服务器均为 `PSERVER/登录器远程配置服务器.exe`。新版目录、补丁和远程登录器路径来自 JSON。原始启动基线档案 `tools/results/start.json` 记录了旧目录的 M2 初始化成功。改动前桌面程序处于等待状态，显示此前保存的 `D:\Mirserver-情怀`。

现有 `Config.ini` 的 `GameDirectory` 同时供控制台和原启停验证脚本读取。情怀四个文件指向 `D:\MirServer`，璀璨四个文件含 `D:\MirServer-璀璨合击` 及 `D:\MirServer-璀璨合击00207-04`。路径替换将这些旧根映射到所选版本各自实际使用的服务端目录。

## 目录与补丁盘点

- 璀璨目录为 `合击集合版本/璀璨合击单机`。服务端目录是 `璀璨服务端/MirServer`。补丁有 183 个文件，共 4,184,677,229 字节。包含 140 个 `Data` 文件、41 个 `Map` 文件、`bluem2_client.dat` 和 `璀璨星王合击.exe`。将覆盖共享目录现有的 80 个文件。
- 情怀目录为 `合击集合版本/情怀合击单机`。服务端目录是 `情怀服务端/Mirserver`。补丁有 111 个文件，共 779,479,445 字节。包含 77 个 `data` 文件、23 个 `map` 文件、9 个 `Sound` 文件、`bluem2_client.dat` 和 `情怀合击.exe`。将覆盖共享目录现有的 41 个文件。
- 共享目录原有 2,349 个文件，根目录包括 `data`、`Map`、`wav` 和两个版本的客户端 EXE。
- 按 Windows 大小写规则比较补丁的相对路径，两个包有 38 个共同路径且内容全部不同。璀璨独有 145 个文件，情怀独有 73 个。共有项包括 `bluem2_client.dat`、`data/items2.wzl`、`data/items2.wzx`、`data/objects26.wzl` 和 `data/objects26.wzx`。

## 实现

```mermaid
flowchart LR
    QML["启动、补丁、路径替换 QML"] --> Controller["GameController"]
    Controller --> Registry["VersionRegistry · 运行目录和 JSON"]
    Controller --> Server["ServerManager · 原 BLUE 启停流程"]
    Controller --> Remote["RemoteLauncherManager · 精确路径重启"]
    Controller --> Client["ClientLauncher · 按已安装版本启动"]
    Controller --> Patch["PatchManager 和 PatchScanner"]
    Controller --> Paths["PathReplacement · 四配置文件事务"]
    Patch --> Files["FileOperations · 备份、暂存、SHA-256"]
    Server --> Process["ProcessLauncher · 工作目录和状态"]
    Remote --> Process
    Client --> Process
```

服务端启停沿用控制台按钮、确认和 M2 状态验证。两套服务端目录直接使用配置解析出的路径。因 PowerShell 的 `Start-Process` 会对含方括号的路径进行通配解析，已改用按字面传递的绝对路径和工作目录。原生确认框使用确认按钮的实际控件 ID 向它所属的对话框发出点击命令。

补丁以共享目录中的实际相对路径为单位。原文件先备份，补丁来源先暂存，两者均核对 SHA-256。每个文件进入修改前写入事务记录。成功后提交持久化安装状态。卸载保留安装后改动的文件，回滚未完成时保留必要的事务数据。服务端配置替换使用原始和写回字节核对，并保留可恢复的原件。

真实客户端测试发现，在含方括号的工作目录启动 PowerShell 时，`Get-Location` 返回了系统 PowerShell 目录。读取客户端进程的 32 位参数验证了错误工作目录。现由 AutoPy 直接传递共享客户端的绝对目录，进程工作目录已重新核对。

## 验收记录

- Qt 5.15.2 / MSVC 2019 x64 Release 构建成功，已部署 `E:\QtObject\AutoPy\debug\AutoPy.exe` 和 Qt 运行依赖。旧版备份在 `E:\QtObject\AutoPy\build\AutoPy_multi_version\AutoPy.before-multiversion.exe`。
- 实际的 8 个服务端配置文件已写入。按独立的字节比对验证璀璨替换 284 处、情怀替换 30 处。每套文件顺序为 `Setup.ini`、`Config.ini`、`DBServer/dbsrc.ini`、`Mir200/!Setup.txt`。对应数量分别为 5、256、10、13 和 5、2、10、13。
- 使用含中文、空格和方括号的独立验证目录 `F:\AutoPy 验证 [BLUE] 20261206`，编译运行 Qt 集成测试和真实版本测试。界面测试覆盖导航、版本切换、未选版本提示及报告渲染。第三版本识别、组件缺失提示、编码与换行、配置回滚、补丁磁盘空间不足、文件占用、安装与卸载中途失败、缺失备份、用户修改留存、重复操作和进程中断恢复均进行了测试。
- 两套远程登录器均通过进程启动验证。璀璨额外检查了重启后 PID 变化和旧实例退出。
- 璀璨和情怀均通过真实服务端启停测试。启动验证对应 M2 初始化并持续存活，关闭验证对应 M2 已退出。
- 两套真实补丁分别安装并验证了 183 和 111 个文件。另开进程并选择另一版本后，卸载仍以真实安装记录为准。独立比较显示原有 2,349 个客户端文件全部恢复到原 SHA-256。情怀客户端运行生成的 `data/imeskin.skn`、`libeay32.dll`、`ssleay32.dll` 和 `wav/sound2.lst` 位于补丁清单之外，卸载按清单保留了它们。
- 两套客户端均以共享客户端目录为实际工作目录，并进入“传奇登陆器”界面。未安装、版本不一致和运行时卸载的检查均已验证。

## 源码和部署改动清单

- 现有工程与界面：`E:\QtObject\AutoPy\AutoPy.pro`、`E:\QtObject\AutoPy\main.cpp`、`E:\QtObject\AutoPy\qml.qrc`、`E:\QtObject\AutoPy\main.qml`、`E:\QtObject\AutoPy\GameStartPage.qml`、`E:\QtObject\AutoPy\StatusIndicator.qml`、`E:\QtObject\AutoPy\gamecontroller.h`、`E:\QtObject\AutoPy\gamecontroller.cpp`。
- 新增构建及界面：`E:\QtObject\AutoPy\AutoPySources.pri`、`E:\QtObject\AutoPy\PatchManagementPage.qml`、`E:\QtObject\AutoPy\PathReplacementPage.qml`。
- 版本与日志：`E:\QtObject\AutoPy\VersionRegistry.h`、`E:\QtObject\AutoPy\VersionRegistry.cpp`、`E:\QtObject\AutoPy\OperationLogger.h`、`E:\QtObject\AutoPy\OperationLogger.cpp`。
- 进程与启动：`E:\QtObject\AutoPy\ProcessLauncher.h`、`E:\QtObject\AutoPy\ProcessLauncher.cpp`、`E:\QtObject\AutoPy\ServerManager.h`、`E:\QtObject\AutoPy\ServerManager.cpp`、`E:\QtObject\AutoPy\RemoteLauncherManager.h`、`E:\QtObject\AutoPy\RemoteLauncherManager.cpp`、`E:\QtObject\AutoPy\ClientLauncher.h`、`E:\QtObject\AutoPy\ClientLauncher.cpp`、`E:\QtObject\AutoPy\tools\Control-BlueGameCenter.ps1`。
- 补丁与配置写入：`E:\QtObject\AutoPy\PatchManager.h`、`E:\QtObject\AutoPy\PatchManager.cpp`、`E:\QtObject\AutoPy\PatchScanner.h`、`E:\QtObject\AutoPy\PatchScanner.cpp`、`E:\QtObject\AutoPy\FileOperations.h`、`E:\QtObject\AutoPy\FileOperations.cpp`、`E:\QtObject\AutoPy\PathReplacement.h`、`E:\QtObject\AutoPy\PathReplacement.cpp`。
- 两份版本配置：`E:\QtObject\AutoPy\config\combined_versions.json`、`E:\QtObject\AutoPy\debug\config\combined_versions.json`。
- 验收和说明：`E:\QtObject\AutoPy\tests\AutoPyIntegration.pro`、`E:\QtObject\AutoPy\tests\AutoPyIntegration.cpp`、`E:\QtObject\AutoPy\README.md`、`E:\QtObject\AutoPy\docs\BLUE多版本开发与验收.md`。
- 璀璨配置：`E:\QtObject\AutoPy\debug\合击集合版本\璀璨合击单机\璀璨服务端\MirServer\Setup.ini`、`E:\QtObject\AutoPy\debug\合击集合版本\璀璨合击单机\璀璨服务端\MirServer\Config.ini`、`E:\QtObject\AutoPy\debug\合击集合版本\璀璨合击单机\璀璨服务端\MirServer\DBServer\dbsrc.ini`、`E:\QtObject\AutoPy\debug\合击集合版本\璀璨合击单机\璀璨服务端\MirServer\Mir200\!Setup.txt`。
- 情怀配置：`E:\QtObject\AutoPy\debug\合击集合版本\情怀合击单机\情怀服务端\Mirserver\Setup.ini`、`E:\QtObject\AutoPy\debug\合击集合版本\情怀合击单机\情怀服务端\Mirserver\Config.ini`、`E:\QtObject\AutoPy\debug\合击集合版本\情怀合击单机\情怀服务端\Mirserver\DBServer\dbsrc.ini`、`E:\QtObject\AutoPy\debug\合击集合版本\情怀合击单机\情怀服务端\Mirserver\Mir200\!Setup.txt`。
- 产物及运行数据：`E:\QtObject\AutoPy\debug\AutoPy.exe`、`E:\QtObject\AutoPy\debug\logs`、`E:\QtObject\AutoPy\debug\PathBackups`。Qt 运行库部署于 `E:\QtObject\AutoPy\debug`，独立的构建暂存目录为 `E:\QtObject\AutoPy\build\AutoPy_multi_version\deployment`。


部署文件的完整绝对路径见 `E:\QtObject\AutoPy\build\AutoPy_multi_version\部署文件清单.txt`。安装和真实进程验收的日志存档在 `E:\QtObject\AutoPy\build\AutoPy_integration\verification-logs`。
