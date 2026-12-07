BLUE GameCenter 自动启停及机器可读结果

文件：Control-BlueGameCenter.ps1、Control-BlueGameCenter.cmd。两个文件放在同一目录。
参数1：GameCenter完整exe路径；参数2：1启动、0停止；CMD可选参数3：本次结果JSON文件路径。

CMD调用：
call "D:\MirServer\tools\Control-BlueGameCenter.cmd" "D:\MirServer\GameCenter.exe" 1 "D:\MirServer\logs\start-result.json"
call "D:\MirServer\tools\Control-BlueGameCenter.cmd" "D:\MirServer\GameCenter.exe" 0 "D:\MirServer\logs\stop-result.json"
未指定第3项时仍会输出JSON；更换安装目录只需修改传入路径。

调用方自动判断（批处理示例）：
call "D:\MirServer\tools\Control-BlueGameCenter.cmd" "D:\MirServer\GameCenter.exe" 1
set "BLUE_RESULT_CODE=%ERRORLEVEL%"
if "%BLUE_RESULT_CODE%"=="0" (echo START_SUCCESS) else (echo START_FAILED_OR_UNVERIFIED code=%BLUE_RESULT_CODE%)

程序调用示例（Python标准库，无需第三方模块；仅示例，不是脚本的依赖）：
import subprocess, json
p = subprocess.run([
    'powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
    r'D:\MirServer\tools\Control-BlueGameCenter.ps1',
    r'D:\MirServer\GameCenter.exe', '1'
], capture_output=True, text=True, encoding='ascii', errors='replace')
try:
    result = json.loads(p.stdout)
except ValueError:
    raise RuntimeError('Script could not return JSON: ' + p.stderr)
if p.returncode == 0 and result['success'] and result['serverVerified']:
    print('START_SUCCESS')
else:
    print('START_FAILED_OR_UNVERIFIED', result.get('message'), result.get('exitCode'))

返回协议：
标准输出stdout只包含一行JSON；过程日志及错误说明输出到stderr，避免污染JSON解析。
success：本次调用整体是否成功。
operationSucceeded：启停/检查操作是否成功；写结果文件失败时保留该实际操作结果。
exitCode：与进程退出码一致。
action：原始1/0；inspectOnly：是否仅检查，检查不执行启停。
state：控制台按钮报告的running/stopped，不可单独据此判断M2就绪。
serverVerified：是否完成真实引擎验证。仅UI操作或InspectOnly时为false。
verification：m2_initialized表示引擎初始化成功并稳定存活；server_stopped表示引擎已退出；controller_only表示仅控制台检查；not_verified表示未确认。
message、stage：说明及失败阶段；controllerPid、serverPid用于定位；invocationId区分每次调用；finishedAtUtc为完成时间。

严格成功判定（默认）：
启动：控制台完成启动，按完整路径找到对应M2，读取该进程窗口的“服务器初始化成功”或本次进程启动后的成功日志，并确认进程继续存活至少2秒。
停止：控制台完成停止，且对应M2进程已经不存在。
按钮完成但引擎未就绪不会返回成功；达到超时返回失败及原因。未能读取就绪记录时表示结果未确认，不等同于证明引擎已停止。
现有控制台显示停止但其M2已在运行时，拒绝重复启动；不会强制结束真实服务进程。
该验证不包含真人登录、数据库内容或全网业务健康验收。

引擎路径：
从传入GameCenter目录的Config.ini读取GameDirectory，再定位Mir200\M2Server.exe；没有该项时使用传入控制台所在目录为根目录。没有写死D:\MirServer。
不同目录结构/引擎文件名请直接调用PS1并传入-ServerExePath完整路径；-ServerLogDirectory可覆盖日志目录。
例如：
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "D:\MirServer\tools\Control-BlueGameCenter.ps1" "E:\Blue Console\GameCenter.exe" 1 -ServerExePath "E:\Game Core\MyM2.exe" -ResultFile "E:\results\start.json"

其他可选PS参数：
-TimeoutSeconds：默认300秒，范围5～3600。
-InspectOnly：只检查已经运行的控制台，不启动进程、不点击按钮，不报告serverVerified=true。
-SkipServerVerification：明确要求仅按控制台按钮操作，不验证引擎。此时即使返回0，也只代表控制台动作完成，JSON中serverVerified=false。
-StartButtonText/-StopButtonText：覆盖不同版本的按钮文字；确认框或自绘控件改变时仍需适配选择器。

退出码：
0 调用及所要求的验证成功。
2 路径、动作、超时数值等参数错误。
3 权限、控制台、进程或其他执行错误。
4 超时；包括控制台完成但M2尚未就绪或未能确认。
6 结果文件写入失败；操作本身可能已成功，查看stdout的operationSucceeded与serverVerified。不能因此假定服务器一定未启动。
PowerShell启动、语法或参数类型绑定本身失败时，也可能返回其他非0码且没有JSON；调用方需处理这种基础设施错误。

结果文件：
建议传绝对.json路径，目录可自动创建。JSON采用ASCII转义兼容GBK及所有标准JSON解析器；控制台路径中中文正常保留为解析后的字符。
先写同目录临时文件再原子替换，每次文件与stdout一致，成功和正常失败都会覆盖上一结果。不能忽略进程退出码而只读一个旧结果文件。
写入被拒绝或文件锁定时返回6，旧文件可能保留；以本次stdout、退出码和invocationId为准。并发调用建议每次用不同结果文件。

环境：
Windows PowerShell 5.1，无需安装第三方模块；默认后台启动控制台，不使用固定坐标或SendKeys。现有计划任务、勾选设置照常由GameCenter处理。
脚本须与控制台和引擎处于同用户/会话及合适权限。控制台以管理员运行时，请从相同权限的终端或任务中调用；脚本不自动提权或绕过Windows限制。
计划任务建议选择“仅在用户登录时运行”。自绘界面、不同启动器或不同确认框需适配，未识别时会报错/超时，不盲点坐标。

本轮验证（2026-10-23）：
1.独立控制台按钮启动完成但引擎不存在：退出4、success=false、serverVerified=false，确认等待期间没有误点停止。
2.独立引擎出现初始化成功记录并稳定存活2秒：退出0、success=true、serverVerified=true、verification=m2_initialized。
3.独立控制台停止且引擎不存在：退出0、verification=server_stopped。
4.CMD第三参数、含空格路径、stdout与结果文件一致、成功后失败覆盖旧结果、缺参、路径错误及结果目录不可写入等场景通过。
5.真实控制台仅检查通过。真实进程当前权限阻止交互的错误已返回失败JSON；本轮未完成管理员权限下的真实启停及引擎就绪联合验收，未自动提权。真实GameCenter/M2原进程保持运行。
6.此前版本真实启动和停止按钮操作已通过；本轮新反馈及健康检查主要使用独立测试控制台/引擎验证，不将其表述为已完成新版本真实停服验收。

文件路径：
D:\MirServer\tools\Control-BlueGameCenter.ps1
D:\MirServer\tools\Control-BlueGameCenter.cmd
D:\MirServer\tools\README_BlueGameCenter.txt
备份及独立测试：D:\MirServer\.codex-backups\gamecenter-result-20261023-144856

集成到其他程序 / 整体搬移：
将Control-BlueGameCenter.cmd与Control-BlueGameCenter.ps1一起复制到其他程序的任意目录，保持这两个文件名不变，且放在同一目录。无需修改代码。
CMD通过自身目录（%~dp0）定位PS1，不依赖调用程序的当前工作目录；GameCenter完整路径仍由参数1传入。
例如脚本放在E:\My App\Blue Tools中：
call "E:\QtObject\AutoPy\tools\Control-BlueGameCenter.cmd" "D:\MirServer\GameCenter.exe" 1 "E:\QtObject\AutoPy\tools\results\start.json"
call "E:\My App\Blue Tools\Control-BlueGameCenter.cmd" "D:\MirServer\GameCenter.exe" 0 "E:\My App\results\stop.json"
在PowerShell终端中调用CMD时，使用 & "脚本完整路径" "GameCenter完整路径" 1；不要使用批处理的call关键字。
其他程序推荐直接创建powershell.exe进程，使用独立参数传递接口（如ArgumentList/subprocess参数列表），传入：
-NoLogo -NoProfile -ExecutionPolicy Bypass -File "E:\My App\Blue Tools\Control-BlueGameCenter.ps1" -GameCenterPath "D:\MirServer\GameCenter.exe" -Action 1 -ResultFile "E:\My App\results\start.json"
停止时仅将-Action的值改为0。脚本路径、控制台路径、结果文件路径应由调用程序自己的配置提供。
调用方应等待脚本进程结束，同时消费stdout/stderr，读取退出码并解析stdout的JSON；不要仅启动进程后就判断服务器成功。
默认严格检查时，退出码0且success=true、serverVerified=true表示本次启停验证成功。非0时查看message；若result_output失败还应查看operationSucceeded，避免盲目重试。
本工具属于桌面界面自动化，调用程序须在与GameCenter相同的已登录交互会话中运行，并具有合适权限。Windows服务/Session 0或未登录的后台任务不能直接保证可操作该桌面窗口。
搬移验证：已将两个脚本复制到含空格的新目录，从原工作目录调用；正确找到同目录PS1并返回路径不存在的失败JSON及退出码2。该验证未启动/停止真实服务端。M2Server reload tool:
Files: Invoke-M2ReloadAllScripts.cmd and Invoke-M2ReloadAllScripts.ps1. Keep both in the same directory; the CMD locates the PS1 beside itself, so the pair can be copied into another application directory.
Usage:
call "E:\\My App\\Blue Tools\\Invoke-M2ReloadAllScripts.cmd" "D:\\MirServer\\Mir200\\M2Server.exe"
The script matches the running M2Server by the supplied full path before sending any command. If it is not running, no menu command is sent; exit code 10 and JSON message is "M2Server not running". Success is exit code 0 with success=true, commandDispatched=true and verification=menu_command_accepted. Other execution failures return 11; result-file failures return 6.
Optional argument 2 is timeout seconds (1-300); argument 3 is a JSON result path:
call "E:\\My App\\Blue Tools\\Invoke-M2ReloadAllScripts.cmd" "D:\\MirServer\\Mir200\\M2Server.exe" 20 "E:\\My App\\results\\reload.json"
The script resolves the current menu text path Control > Reload > Scripts > All Scripts on every invocation, without hardcoding a menu ID. It sends a Win32 menu message and does not use coordinates or SendKeys.
Success confirms the command was dispatched and the M2 window/process remained alive during the confirmation interval. If a BLUE version changes captions or uses a custom-drawn menu, the script fails closed. The engine has no universal script-reload readback interface; use M2 logs for business-level confirmation when required.
The caller must wait for the script process, read the single-line JSON from stdout and the exit code, and must not decide immediately after creating the process.



call "E:\QtObject\AutoPy\tools\Control-BlueGameCenter.cmd" "D:\MirServer\GameCenter.exe" 1 "E:\QtObject\AutoPy\tools\logs\start-result.json"
call "E:\QtObject\AutoPy\tools\Control-BlueGameCenter.cmd" "D:\MirServer\GameCenter.exe" 0 "E:\QtObject\AutoPy\tools\logs\stop-result.json"

退出码 exitCode：0  操作完成且服务状态验证成功。
非 0：调用失败或未能确认，具体原因在 JSON 的 message 中。
标准输出只返回一行 JSON，也可指定结果文件。
返回结果：



call "D:\MirServer\tools\Invoke-M2ReloadAllScripts.cmd" "D:\MirServer\Mir200\M2Server.exe" 20 "D:\MirServer\logs\reload-result.json"
退出码 exitCode= 0 且 JSON 中 success=true、commandDispatched=true 时，调用方即可判定命令执行成功。
json格式：
{
  "success": true,
  "exitCode": 0,
  "commandDispatched": true,
  "verification": "menu_command_accepted"
}