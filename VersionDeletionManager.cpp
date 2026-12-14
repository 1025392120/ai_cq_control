#include "VersionDeletionManager.h"
#include "OperationLogger.h"
#include <QDir>
#include <QMetaObject>
#include <QtConcurrentRun>

VersionDeletionManager::VersionDeletionManager(const QString &appDir, QObject *parent)
    : QObject(parent), m_appDir(appDir)
{
    connect(&m_watcher, &QFutureWatcher<OperationResult>::finished, this, [this] {
        const OperationResult result = m_watcher.result();
        // 文件操作结束后只通知外部刷新目录状态，不调用版本选择、解压或路径替换。
        emit contentsChanged(result.success || VersionPackageCleaner::hasPendingCleanup(m_version.package));
        m_status = result.success ? 2 : 3;
        m_message = result.success ? QStringLiteral("删除版本已成功") : QStringLiteral("删除版本失败");
        for (int i = 0; i < m_steps.size(); ++i) {
            QVariantMap step = m_steps.at(i).toMap();
            if (step.value("status").toInt() != 1) continue;
            step["status"] = result.success ? 2 : 3;
            step["message"] = result.success ? QStringLiteral("清理任务已完成。") : result.message;
            m_steps[i] = step;
        }
        emit progressChanged();
        if (!result.success) {
            const QVariantMap phases{{"cleanupCheck", QStringLiteral("检查清理范围")},
                {"delete", QStringLiteral("删除文件和目录")}, {"verify", QStringLiteral("复查删除残留")},
                {"authorization", QStringLiteral("申请管理员权限")}};
            m_failureDetails = QStringLiteral("失败步骤：%1\n版本目录：%2\n详细原因：\n%3")
                .arg(phases.value(m_phase, QStringLiteral("删除版本")).toString(),
                     QDir::toNativeSeparators(m_version.package), result.message);
            m_failureDetails.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
            m_failureDetails.replace(QLatin1Char('\r'), QLatin1Char('\n'));
            updateProgress(QStringLiteral("result"), m_failureDetails, 3, 0, 0);
        }
        m_busy = false;
        OperationLogger(m_appDir, QStringLiteral("version_delete"), m_version.name).write(
            result.success ? QStringLiteral("成功") : QStringLiteral("失败"), result.message);
        emit statusChanged();
        emit busyChanged();
    });
}

VersionDeletionManager::~VersionDeletionManager()
{
    m_watcher.waitForFinished();
}

void VersionDeletionManager::reset()
{
    if (m_busy) return;
    m_status = 0;
    m_message.clear();
    m_failureDetails.clear();
    m_phase.clear();
    m_steps.clear();
    emit statusChanged();
    emit progressChanged();
}

void VersionDeletionManager::removeVersion(const VersionInfo &version)
{
    if (m_busy) return;
    reset();
    m_version = version;
    m_busy = true;
    m_status = 1;
    m_message = QStringLiteral("正在删除版本…");
    emit statusChanged();
    emit busyChanged();
    const QString appDir = m_appDir;
    const QString package = version.package;
    const VersionPackageCleaner::Progress progress = [this](const QString &phase, const QString &message,
                                                           int status, qint64 completed, qint64 total) {
        QMetaObject::invokeMethod(this, [this, phase, message, status, completed, total] {
            if (m_busy) updateProgress(phase, message, status, completed, total);
        }, Qt::QueuedConnection);
    };
    m_watcher.setFuture(QtConcurrent::run([appDir, package, progress] {
        return VersionPackageCleaner(appDir).clear(package, progress);
    }));
}

void VersionDeletionManager::updateProgress(const QString &phase, const QString &message, int status,
                                          qint64 completed, qint64 total)
{
    if (status == 1) m_phase = phase;
    const QVariantMap item{{"phase", phase}, {"message", message}, {"status", status},
                           {"completed", completed}, {"total", total}};
    int index = 0;
    while (index < m_steps.size() && m_steps.at(index).toMap().value("phase").toString() != phase) ++index;
    if (index == m_steps.size()) m_steps.append(item);
    else {
        if (m_steps.at(index).toMap() == item) return;
        m_steps[index] = item;
    }
    emit progressChanged();
}
