#include "gamecontroller.h"
#include "OperationLogger.h"

#include <QDir>
#include <QtConcurrentRun>

QVector<VersionInfo> GameController::versionSnapshot() const
{
    QVector<VersionInfo> snapshot;
    for (const QVariant &choice : m_choices) {
        const auto *item = m_registry.find(choice.toMap().value(QStringLiteral("id")).toString());
        if (item) snapshot.append(*item);
    }
    return snapshot;
}

void GameController::beginServerVersionSwitch(const VersionInfo &target)
{
    launchUpdate(m_serverStart, 1, QStringLiteral("正在检查其他版本的服务端运行状态…"));
    m_versionSwitch.prepareServer(target, versionSnapshot(), [this, target](const QString &message) {
        launchUpdate(m_serverStart, 1, message);
        OperationLogger(m_appDir, QStringLiteral("server"), target.name).write(QStringLiteral("切换版本"), message);
    }, [this, target](const OperationResult &result) {
        if (!result.success) {
            finishLaunch(m_serverStart, QStringLiteral("server"), QStringLiteral("启动服务端"), target.name, result);
            return;
        }
        // 保留原来的路径修正、自动配置及引擎初始化顺序。
        launchUpdate(m_serverStart, 1, QStringLiteral("正在检查并修正所选版本的服务端路径…"));
        const QString appDir = m_appDir;
        m_serverPreparationWatcher.setFuture(QtConcurrent::run([appDir, target] {
            return PathReplacement::run(appDir, target);
        }));
    });
}

void GameController::beginClientVersionSwitch(const VersionInfo &target)
{
    launchUpdate(m_versionClient, 1, QStringLiteral("正在检查其他版本的客户端运行状态…"));
    m_versionSwitch.prepareClient(target, versionSnapshot(), [this, target](const QString &message) {
        launchUpdate(m_versionClient, 1, message);
        OperationLogger(m_appDir, QStringLiteral("version_client"), target.name).write(QStringLiteral("切换版本"), message);
    }, [this, target](const OperationResult &result) {
        if (!result.success) {
            finishLaunch(m_versionClient, QStringLiteral("version_client"), QStringLiteral("启动客户端"), target.name, result);
            return;
        }
        launchSelectedClient(target);
    });
}
