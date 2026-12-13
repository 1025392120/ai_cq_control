#include "GameCenterConfigurator.h"
#include "OperationLogger.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QVariant>
#include <memory>

GameCenterConfigurator::GameCenterConfigurator(const QString &appDir, QObject *parent)
    : QObject(parent), m_appDir(appDir)
{
    reset();
}

GameCenterConfigurator::~GameCenterConfigurator()
{
    // Stop callbacks while this object's state is still alive. Destroying a running
    // QProcess can otherwise emit finished() during member destruction.
    const auto processes = m_launcher.findChildren<QProcess *>();
    for (auto *process : processes) {
        process->disconnect();
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(1000);
        }
    }
}

void GameCenterConfigurator::reset()
{
    if (m_busy)
        return;
    m_status = 0;
    m_message = QStringLiteral("等待执行自动配置");
    emit statusChanged();
}

void GameCenterConfigurator::skip()
{
    if (m_busy)
        return;
    m_status = 0;
    m_message = QStringLiteral("自动配置已关闭，本次直接启动游戏服务器");
    emit statusChanged();
}

void GameCenterConfigurator::configure(const QString &exe, const QString &versionName, qint64 controllerPid)
{
    if (m_busy)
        return;
    m_busy = true;
    m_status = 1;
    m_message = QStringLiteral("正在执行 GameCenter 配置向导…");
    emit busyChanged();
    emit statusChanged();
    const QString path = QDir::toNativeSeparators(QFileInfo(exe).absoluteFilePath());
    OperationLogger(m_appDir, QStringLiteral("gamecenter_configuration"), versionName)
        .write(QStringLiteral("开始"), path);

    QFile source(QStringLiteral(":/scripts/Configure-BlueGameCenter.ps1"));
    if (!QFileInfo(exe).isFile() || !source.open(QIODevice::ReadOnly)) {
        finish(versionName, {false, QStringLiteral("GameCenter 程序不存在或无法读取内嵌配置脚本。\n") + path});
        return;
    }
    const auto temporary = std::make_shared<QTemporaryDir>(
        QDir::temp().filePath(QStringLiteral("AutoPy-GameCenterConfig-XXXXXX")));
    const QString scriptPath = temporary->filePath(QStringLiteral("Configure-BlueGameCenter.ps1"));
    QString error;
    const QByteArray script = source.readAll();
    if (!temporary->isValid() || script.isEmpty() || !FileOperations::write(scriptPath, script, &error)) {
        finish(versionName, {false, QStringLiteral("无法准备 GameCenter 配置脚本。\n") + error});
        return;
    }
    QStringList arguments{QStringLiteral("-File"), QDir::toNativeSeparators(scriptPath),
                          QStringLiteral("-GameCenterPath"), path,
                          QStringLiteral("-TimeoutSeconds"), QStringLiteral("90")};
    if (controllerPid > 0)
        arguments << QStringLiteral("-ControllerPid") << QString::number(controllerPid);
    m_launcher.runPowerShell(arguments,
        QFileInfo(exe).absolutePath(), 105000,
        [this, temporary, path, versionName, controllerPid](const ProcessLauncher::Result &process) {
            const QJsonObject result = QJsonDocument::fromJson(process.output).object();
            const bool verified = !process.timedOut && process.normalExit && process.exitCode == 0 &&
                result.value(QStringLiteral("exitCode")).toInt(-1) == 0 &&
                result.value(QStringLiteral("success")).toBool() &&
                result.value(QStringLiteral("configurationVerified")).toBool() &&
                result.value(QStringLiteral("controllerPid")).toInt() > 0 &&
                (controllerPid == 0 || result.value(QStringLiteral("controllerPid")).toVariant().toLongLong() == controllerPid) &&
                result.value(QStringLiteral("completedSteps")).toInt() == 9 &&
                result.value(QStringLiteral("confirmedDialogs")).toInt() == 3 &&
                result.value(QStringLiteral("verification")).toString() == QStringLiteral("wizard_completed") &&
                QDir::fromNativeSeparators(result.value(QStringLiteral("gameCenterPath")).toString())
                    .compare(QDir::fromNativeSeparators(path), Qt::CaseInsensitive) == 0;
            QString message = result.value(QStringLiteral("message")).toString();
            if (process.timedOut)
                message = QStringLiteral("GameCenter 自动配置超时，请检查当前向导页或提示弹窗。");
            else if (!process.error.isEmpty())
                message = process.error;
            else if (!verified && message.isEmpty())
                message = QStringLiteral("未收到有效的配置结果（退出码 %1）。\n%2")
                    .arg(process.exitCode).arg(QString::fromLocal8Bit(process.diagnostics));
            if (verified)
                message = QStringLiteral("GameCenter 九步配置及三次弹窗确认已完成。");
            else if (!result.isEmpty())
                message = QStringLiteral("自动配置未完成（阶段：%1，已完成 %2 步，已确认 %3 个弹窗）。\n%4")
                    .arg(result.value(QStringLiteral("stage")).toString())
                    .arg(result.value(QStringLiteral("completedSteps")).toInt())
                    .arg(result.value(QStringLiteral("confirmedDialogs")).toInt()).arg(message);
            finish(versionName, {verified, path + QLatin1Char('\n') + message});
        });
}

void GameCenterConfigurator::finish(const QString &versionName, const OperationResult &result)
{
    const OperationLogger log(m_appDir, QStringLiteral("gamecenter_configuration"), versionName);
    log.write(result.success ? QStringLiteral("成功") : QStringLiteral("失败"), result.message);
    m_status = result.success ? 2 : 3;
    m_message = log.withPath(result.message);
    m_busy = false;
    emit statusChanged();
    emit busyChanged();
    emit completed(result.success, m_message);
}
