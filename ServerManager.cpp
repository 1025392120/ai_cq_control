#include "ServerManager.h"
#include "ProcessLauncher.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <memory>

ServerManager::ServerManager(ProcessLauncher &launcher) : m_launcher(launcher)
{
}

void ServerManager::run(const QString &exe, bool starting,
                        std::function<void(const OperationResult &)> done)
{
    const QString path = QDir::toNativeSeparators(exe);
    if (!QFileInfo(exe).isFile()) {
        done({false, QStringLiteral("找不到服务端启动程序。\n%1").arg(path)});
        return;
    }
    QFile source(QStringLiteral(":/scripts/Control-BlueGameCenter.ps1"));
    if (!source.open(QIODevice::ReadOnly)) {
        done({false, QStringLiteral("无法读取内嵌的服务端启停脚本。\n%1").arg(path)});
        return;
    }
    const auto temporary = std::make_shared<QTemporaryDir>(
        QDir(QDir::tempPath()).filePath(QStringLiteral("AutoPy-BlueGameCenter-XXXXXX")));
    if (!temporary->isValid()) {
        done({false, QStringLiteral("无法创建服务端脚本的临时目录。\n%1").arg(path)});
        return;
    }
    const QString scriptPath = temporary->filePath(QStringLiteral("Control-BlueGameCenter.ps1"));
    const QByteArray script = source.readAll();
    QString error;
    if (script.isEmpty() || !FileOperations::write(scriptPath, script, &error)) {
        done({false, QStringLiteral("无法准备服务端脚本。\n%1\n%2").arg(path, error)});
        return;
    }
    const QString action = starting ? QStringLiteral("1") : QStringLiteral("0");
    const QString engine = QDir(QFileInfo(exe).absolutePath()).filePath(QStringLiteral("Mir200/M2Server.exe"));
    m_launcher.runPowerShell(
        {QStringLiteral("-File"), QDir::toNativeSeparators(scriptPath),
         QStringLiteral("-GameCenterPath"), path, QStringLiteral("-Action"), action,
         QStringLiteral("-ServerExePath"), QDir::toNativeSeparators(engine)},
        QFileInfo(exe).absolutePath(), 315000,
        [done, temporary, path, engine, starting, action](const ProcessLauncher::Result &process) {
            const QJsonObject result = QJsonDocument::fromJson(process.output).object();
            const QString verification = starting ? QStringLiteral("m2_initialized")
                                                  : QStringLiteral("server_stopped");
            const bool verified = !process.timedOut && process.normalExit && process.exitCode == 0 &&
                result.value(QStringLiteral("exitCode")).toInt(-1) == 0 &&
                result.value(QStringLiteral("success")).toBool() &&
                result.value(QStringLiteral("operationSucceeded")).toBool() &&
                result.value(QStringLiteral("serverVerified")).toBool() &&
                QDir::fromNativeSeparators(result.value(QStringLiteral("gameCenterPath")).toString())
                    .compare(QDir::fromNativeSeparators(path), Qt::CaseInsensitive) == 0 &&
                QDir::fromNativeSeparators(result.value(QStringLiteral("serverExePath")).toString())
                    .compare(QDir::fromNativeSeparators(engine), Qt::CaseInsensitive) == 0 &&
                result.value(QStringLiteral("action")).toString() == action &&
                result.value(QStringLiteral("verification")).toString() == verification;
            if (verified) {
                const QString message = starting ? QStringLiteral("服务端启动成功，M2 已初始化。")
                                                 : QStringLiteral("服务端已关闭，M2 已退出。");
                done({true, message + QStringLiteral("\n") + path + QStringLiteral("\n") +
                            QStringLiteral("M2：") + result.value(QStringLiteral("serverExePath")).toString() +
                            QStringLiteral("\n") +
                            result.value(QStringLiteral("message")).toString()});
                return;
            }
            QString reason = result.value(QStringLiteral("message")).toString();
            if (result.value(QStringLiteral("verification")).toString() == QStringLiteral("controller_suspended"))
                reason = QStringLiteral("服务端控制台进程已被挂起（PID %1），无法启动 M2。请关闭该异常 GameCenter 进程后重试。")
                    .arg(result.value(QStringLiteral("controllerPid")).toInt());
            else if (result.value(QStringLiteral("verification")).toString() == QStringLiteral("controller_unavailable"))
                reason = QStringLiteral("服务端控制台未在 15 秒内显示启动按钮（PID %1）。请检查控制台弹窗、挂起进程和运行权限。")
                    .arg(result.value(QStringLiteral("controllerPid")).toInt());
            if (process.timedOut)
                reason = QStringLiteral("等待服务端操作结果超时。");
            else if (!process.error.isEmpty())
                reason = process.error;
            else if (reason.isEmpty())
                reason = QStringLiteral("未收到有效的服务端验证结果（退出码 %1）。\n%2")
                    .arg(process.exitCode).arg(QString::fromLocal8Bit(process.diagnostics));
            done({false, path + QStringLiteral("\n") + reason});
        });
}
