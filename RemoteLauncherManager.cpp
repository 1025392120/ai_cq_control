#include "RemoteLauncherManager.h"
#include "ProcessLauncher.h"

#include <QDir>
#include <QFileInfo>

RemoteLauncherManager::RemoteLauncherManager(ProcessLauncher &launcher) : m_launcher(launcher)
{
}

void RemoteLauncherManager::start(const QString &exe, std::function<void(const OperationResult &)> done)
{
    const QFileInfo file(exe);
    if (!file.isFile()) {
        done({false, QStringLiteral("找不到远程登录器。\n%1").arg(QDir::toNativeSeparators(exe))});
        return;
    }
    // 只复用与所选版本路径一致的远程登录器。
    const QString command = QStringLiteral(R"PS(
        $target=[IO.Path]::GetFullPath($target)
        function Get-TargetProcesses {
            foreach($process in [Diagnostics.Process]::GetProcessesByName([IO.Path]::GetFileNameWithoutExtension($target))) {
                $item=Get-CimInstance Win32_Process -Filter ('ProcessId = ' + $process.Id)
                if($item -and !$item.ExecutablePath){throw ('Unable to verify launcher path, PID '+$process.Id)}
                if($item.ExecutablePath -and [string]::Equals([IO.Path]::GetFullPath($item.ExecutablePath),$target,[StringComparison]::OrdinalIgnoreCase)){
                    $process
                }
            }
        }
        if(@(Get-TargetProcesses).Count -gt 0){Write-Output 'AUTOPY_ALREADY_RUNNING'; return}
        $p=Start-LiteralExe $target $workingDirectory
        Start-Sleep -Seconds 2
        $p.Refresh()
        if($p.HasExited){throw ('The launcher exited immediately, exit code: '+$p.ExitCode)}
        Write-Output ('AUTOPY_STARTED '+$p.Id)
    )PS");
    m_launcher.runCommand(command, file.absolutePath(), 45000,
                          [exe, done](const ProcessLauncher::Result &result) {
        if (result.normalExit && result.exitCode == 0 && result.output.trimmed() == "AUTOPY_ALREADY_RUNNING") {
            done({true, QStringLiteral("已经启动远程登录器。")});
            return;
        }
        done(ProcessLauncher::launchResult(result, exe, QStringLiteral("远程登录器")));
    }, QDir::toNativeSeparators(exe));
}

void RemoteLauncherManager::stop(const QString &target, bool directory,
                                 std::function<void(const OperationResult &)> done)
{
    if (!QDir::isAbsolutePath(target) || (directory && QDir(target).isRoot())) {
        done({false, QStringLiteral("关闭失败：无效的进程目标路径。")});
        return;
    }
    const QString command = QStringLiteral(R"PS(
        $target=[IO.Path]::GetFullPath($target)
        $directory=%1
        $prefix=$target.TrimEnd('\')+'\'
        $knownNames=@([IO.Path]::GetFileName($target))
        if($directory) {
            $knownNames=@('bluem2_client.dat')
            if(Test-Path -LiteralPath $target -PathType Container) {
                $knownNames+=@(Get-ChildItem -LiteralPath $target -Filter '*.exe' -File -Recurse | Select-Object -ExpandProperty Name)
            }
        }
        function Get-TargetProcesses {
            $items=@(Get-CimInstance Win32_Process -ErrorAction Stop)
            foreach($item in $items) {
                if(!$item.ExecutablePath -and $knownNames -contains $item.Name) {
                    throw ('Unable to verify process path, PID '+$item.ProcessId)
                }
            }
            @($items | Where-Object {
                $_.ExecutablePath -and (
                    ($directory -and $_.ExecutablePath.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)) -or
                    (!$directory -and [string]::Equals($_.ExecutablePath,$target,[StringComparison]::OrdinalIgnoreCase)))
            })
        }
        foreach($item in @(Get-TargetProcesses)) {
            $process=Get-Process -Id $item.ProcessId -ErrorAction SilentlyContinue
            if($process) {
                $actual=$process.MainModule.FileName
                if(![string]::Equals($actual,$item.ExecutablePath,[StringComparison]::OrdinalIgnoreCase)) {
                    throw 'Process path changed before shutdown'
                }
                Stop-Process -InputObject $process -Force -ErrorAction Stop
            }
        }
        $limit=(Get-Date).AddSeconds(12)
        do {
            $alive=@(Get-TargetProcesses)
            if($alive.Count -eq 0){Write-Output 'AUTOPY_STOPPED'; return}
            Start-Sleep -Milliseconds 250
        } while((Get-Date) -lt $limit)
        throw 'Processes did not exit in time'
    )PS").arg(directory ? QStringLiteral("$true") : QStringLiteral("$false"));
    m_launcher.runCommand(command, QDir::tempPath(), 30000,
                          [done](const ProcessLauncher::Result &result) {
        const bool success = result.normalExit && result.exitCode == 0 && result.output.trimmed() == "AUTOPY_STOPPED";
        done({success, success ? QStringLiteral("已关闭（未运行时无需重复关闭）。")
                              : QStringLiteral("关闭失败：%1").arg(result.timedOut ? QStringLiteral("等待关闭超时")
                                  : !result.error.isEmpty() ? result.error : QString::fromUtf8(result.diagnostics))});
    }, QDir::toNativeSeparators(target));
}
