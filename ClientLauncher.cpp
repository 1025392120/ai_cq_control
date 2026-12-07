#include "ClientLauncher.h"
#include "PatchManager.h"
#include "PatchScanner.h"
#include "ProcessLauncher.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <memory>

ClientLauncher::ClientLauncher(ProcessLauncher &launcher) : m_launcher(launcher)
{
}

void ClientLauncher::start(const QString &appDir, const QString &clientDir, const VersionInfo &version,
                           std::function<void(const OperationResult &)> done)
{
    const QString dataDir = QDir(QFileInfo(clientDir).absolutePath()).filePath(QStringLiteral("PatchData"));
    QString error;
    if (!PatchScanner::safeTarget(dataDir, QStringLiteral("patch.lock"), &error) ||
        !QDir().mkpath(dataDir)) {
        done({false, QStringLiteral("无法访问补丁状态目录。\n%1\n%2").arg(dataDir, error)});
        return;
    }
    const auto lock = std::make_shared<QLockFile>(QDir(dataDir).filePath(QStringLiteral("patch.lock")));
    lock->setStaleLockTime(0);
    if (!lock->tryLock(0)) {
        done({false, QStringLiteral("共享客户端正在进行补丁操作，请稍后重试。")});
        return;
    }
    const auto fail = [&](const QString &message) {
        lock->unlock();
        done({false, message});
    };
    const PatchStatus state = PatchManager(appDir, clientDir).status();
    if (!state.error.isEmpty()) {
        fail(state.error);
        return;
    }
    if (state.pending) {
        fail(QStringLiteral("存在未完成的补丁事务，请在补丁管理页面恢复。"));
        return;
    }
    if (state.id.isEmpty()) {
        fail(QStringLiteral("请先安装所选版本的客户端补丁。"));
        return;
    }
    if (state.id != version.id) {
        fail(QStringLiteral("当前安装的是 %1补丁，请先卸载当前补丁，再安装%2补丁。")
                 .arg(state.name, version.name));
        return;
    }
    const QString exe = QDir(clientDir).filePath(version.clientExe);
    if (!PatchScanner::safeTarget(clientDir, version.clientExe, &error)) {
        fail(error);
        return;
    }
    QFile file(exe);
    if (!QFileInfo(exe).isFile() || !file.open(QIODevice::ReadOnly)) {
        fail(QStringLiteral("找不到客户端启动程序或文件不可读。\n%1\n%2")
                 .arg(QDir::toNativeSeparators(exe), file.errorString()));
        return;
    }
    file.close();
    const QString command = QStringLiteral(R"PS(
        $p=Start-LiteralExe $target $workingDirectory
        Start-Sleep -Seconds 2
        $p.Refresh()
        if($p.HasExited){throw ('The client exited immediately, exit code: '+$p.ExitCode)}
        Write-Output ('AUTOPY_STARTED '+$p.Id)
    )PS");
    m_launcher.runCommand(command, clientDir, 15000,
                          [exe, lock, done](const ProcessLauncher::Result &result) {
        lock->unlock();
        done(ProcessLauncher::launchResult(result, exe, QStringLiteral("客户端")));
    }, QDir::toNativeSeparators(exe));
}
