#include "ServerManager.h"
#include "ProcessLauncher.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QVariant>
#include <memory>

ServerManager::ServerManager(ProcessLauncher &launcher) : m_launcher(launcher)
{
}

void ServerManager::run(const QString &exe, bool starting,
                        std::function<void(const OperationResult &)> done)
{
    runOperation(exe, starting, false, 0, [done](const OperationResult &result, qint64) { done(result); });
}

void ServerManager::openController(const QString &exe,
                                   std::function<void(const OperationResult &, qint64)> done)
{
    runOperation(exe, true, true, 0, done);
}

void ServerManager::startPrepared(const QString &exe, qint64 controllerPid,
                                  std::function<void(const OperationResult &)> done)
{
    if (controllerPid <= 0) {
        done({false, QStringLiteral("缺少已经完成配置的 GameCenter 进程标识。")});
        return;
    }
    runOperation(exe, true, false, controllerPid,
                 [done](const OperationResult &result, qint64) { done(result); });
}

void ServerManager::runOperation(const QString &exe, bool starting, bool openOnly, qint64 controllerPid,
                                std::function<void(const OperationResult &, qint64)> done)
{
    const auto fail = [done](const QString &message) { done({false, message}, 0); };
    const QString path = QDir::toNativeSeparators(exe);
    if (!QFileInfo(exe).isFile()) {
        fail(QStringLiteral("找不到服务端启动程序。\n%1").arg(path));
        return;
    }
    QFile source(QStringLiteral(":/scripts/Control-BlueGameCenter.ps1"));
    if (!source.open(QIODevice::ReadOnly)) {
        fail(QStringLiteral("无法读取内嵌的服务端启停脚本。\n%1").arg(path));
        return;
    }
    const auto temporary = std::make_shared<QTemporaryDir>(
        QDir(QDir::tempPath()).filePath(QStringLiteral("AutoPy-BlueGameCenter-XXXXXX")));
    if (!temporary->isValid()) {
        fail(QStringLiteral("无法创建服务端脚本的临时目录。\n%1").arg(path));
        return;
    }
    const QString scriptPath = temporary->filePath(QStringLiteral("Control-BlueGameCenter.ps1"));
    const QByteArray script = source.readAll();
    QString error;
    if (script.isEmpty() || !FileOperations::write(scriptPath, script, &error)) {
        fail(QStringLiteral("无法准备服务端脚本。\n%1\n%2").arg(path, error));
        return;
    }
    const QString action = starting ? QStringLiteral("1") : QStringLiteral("0");
    const QString engine = QDir(QFileInfo(exe).absolutePath()).filePath(QStringLiteral("Mir200/M2Server.exe"));
    QStringList arguments{QStringLiteral("-File"), QDir::toNativeSeparators(scriptPath),
         QStringLiteral("-GameCenterPath"), path, QStringLiteral("-Action"), action,
         QStringLiteral("-ServerExePath"), QDir::toNativeSeparators(engine)};
    if (openOnly)
        arguments << QStringLiteral("-OpenOnly") << QStringLiteral("-TimeoutSeconds") << QStringLiteral("20");
    if (controllerPid > 0)
        arguments << QStringLiteral("-PreparedControllerPid") << QString::number(controllerPid);
    if (starting && !openOnly)
        arguments << QStringLiteral("-ActivationConfigPath") << QDir::toNativeSeparators(
            QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("cqbb/server_activation.json")));
    m_launcher.runPowerShell(arguments, QFileInfo(exe).absolutePath(), openOnly ? 35000 : 315000,
        [done, temporary, path, engine, starting, action, openOnly, controllerPid](const ProcessLauncher::Result &process) {
            const QJsonObject result = QJsonDocument::fromJson(process.output).object();
            const qint64 actualPid = result.value(QStringLiteral("controllerPid")).toVariant().toLongLong();
            const QString verification = openOnly ? QStringLiteral("controller_ready")
                : starting ? QStringLiteral("m2_initialized")
                                                  : QStringLiteral("server_stopped");
            const bool verified = !process.timedOut && process.normalExit && process.exitCode == 0 &&
                result.value(QStringLiteral("exitCode")).toInt(-1) == 0 &&
                result.value(QStringLiteral("success")).toBool() &&
                result.value(QStringLiteral("operationSucceeded")).toBool() &&
                actualPid > 0 && (controllerPid == 0 || actualPid == controllerPid) &&
                (openOnly || result.value(QStringLiteral("serverVerified")).toBool()) &&
                (starting || result.value(QStringLiteral("controllerExited")).toBool()) &&
                QDir::fromNativeSeparators(result.value(QStringLiteral("gameCenterPath")).toString())
                    .compare(QDir::fromNativeSeparators(path), Qt::CaseInsensitive) == 0 &&
                (openOnly || QDir::fromNativeSeparators(result.value(QStringLiteral("serverExePath")).toString())
                    .compare(QDir::fromNativeSeparators(engine), Qt::CaseInsensitive) == 0) &&
                result.value(QStringLiteral("action")).toString() == action &&
                result.value(QStringLiteral("verification")).toString() == verification;
            if (verified) {
                if (openOnly) {
                    done({true, QStringLiteral("GameCenter 已就绪，尚未执行游戏服务器启动流程。\n") + path}, actualPid);
                    return;
                }
                const QString message = starting ? QStringLiteral("服务端启动成功，M2 已初始化。")
                                                 : QStringLiteral("服务端已关闭，M2 和 GameCenter 已退出。");
                const QString activation = starting && result.value(QStringLiteral("activationDetected")).toBool()
                    ? QStringLiteral("\n自动激活已完成，已依次尝试 %1 个配置激活码。")
                        .arg(result.value(QStringLiteral("activationAttempts")).toInt()) : QString();
                const QString gatewayActivation = starting && result.value(QStringLiteral("gatewayActivationDetected")).toBool()
                    ? QStringLiteral("\n游戏网关自动激活已完成（%1 个网关）。")
                        .arg(result.value(QStringLiteral("gatewayActivationAttempts")).toInt()) : QString();
                done({true, message + QStringLiteral("\n") + path + QStringLiteral("\n") +
                            QStringLiteral("M2：") + result.value(QStringLiteral("serverExePath")).toString() +
                            activation + gatewayActivation +
                            QStringLiteral("\n") +
                            result.value(QStringLiteral("message")).toString()}, actualPid);
                return;
            }
            QString reason = result.value(QStringLiteral("message")).toString();
            if (result.value(QStringLiteral("verification")).toString() == QStringLiteral("gateway_activation_failed"))
                reason = QStringLiteral("游戏网关激活失败，服务端启动失败。\n") + reason;
            else if (result.value(QStringLiteral("verification")).toString() == QStringLiteral("activation_failed"))
                reason = QStringLiteral("激活码激活失败，服务端启动失败。\n") + reason;
            else if (!starting && result.value(QStringLiteral("stage")).toString() == QStringLiteral("controller_exit"))
                reason = QStringLiteral("M2 已停止，但 GameCenter 未能正常退出，请检查控制台弹窗和运行权限。\n") + reason;
            else if (result.value(QStringLiteral("verification")).toString() == QStringLiteral("missing_components"))
                reason = QStringLiteral("配置要求启动的服务端组件缺失。请从可信且配套的服务端包补齐，并检查安全软件隔离记录。\n") + reason;
            else if (result.value(QStringLiteral("verification")).toString() == QStringLiteral("controller_suspended"))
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
            done({false, path + QStringLiteral("\n") + reason}, 0);
        });
}
