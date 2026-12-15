#include "RemoteLauncherManager.h"
#include "ProcessLauncher.h"
#include "ProcessShutdown.h"

#include <QFutureWatcher>
#include <QtConcurrentRun>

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
    // 原生句柄校验不依赖 CIM 快照，允许登录器退出时子客户端同时自然退出。
    auto *watcher = new QFutureWatcher<OperationResult>(&m_launcher);
    QObject::connect(watcher, &QFutureWatcher<OperationResult>::finished, watcher, [watcher, done] {
        const OperationResult result = watcher->result();
        watcher->deleteLater();
        done(result);
    });
    watcher->setFuture(QtConcurrent::run([target, directory] {
        return ProcessShutdown::stop(target, directory);
    }));
}
