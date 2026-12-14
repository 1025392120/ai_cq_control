#include "gamecontroller.h"
#include "OperationLogger.h"

void GameController::initializeVersionDeletion()
{
    connect(this, &GameController::busyChanged, this, &GameController::deleteAvailabilityChanged);
    connect(this, &GameController::selectionChanged, this, &GameController::deleteAvailabilityChanged);
    connect(this, &GameController::versionsChanged, this, &GameController::deleteAvailabilityChanged);
    connect(&m_versionDeletion, &VersionDeletionManager::busyChanged, this, &GameController::busyChanged);
    connect(&m_versionDeletion, &VersionDeletionManager::contentsChanged, this, [this](bool changed) {
        QString error;
        if (m_registry.reload(&error, false)) {
            m_choices = m_registry.choices();
            m_versionMessage.clear();
            if (changed) {
                resetLaunchStatus();
                m_pathReport.clear();
                m_pathReportHtml.clear();
                m_pathResults.clear();
                m_pathOperation = {};
                emit pathReportChanged();
            }
        } else {
            m_versionMessage = error;
            OperationLogger(m_appDir, QStringLiteral("version_delete"), selectedVersion()).write(
                QStringLiteral("刷新失败"), error);
        }
        emit versionsChanged();
        emit selectionChanged();
        refreshPathInspection();
    });
}

bool GameController::canDeleteVersion() const
{
    const VersionInfo *selected = version();
    if (busy() || !selected) return false;
    QStringList entries;
    QString error;
    // 目录权限不足时仍允许点击，清理类会申请管理员授权并返回具体结果。
    return !VersionPackageCleaner::listRemovable(selected->package, &entries, &error) || !entries.isEmpty() ||
           VersionPackageCleaner::hasPendingCleanup(selected->package);
}

void GameController::deleteVersion()
{
    if (!canDeleteVersion()) return;
    m_versionDeletion.removeVersion(*version());
}
