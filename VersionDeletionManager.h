#pragma once

#include "VersionPackageCleaner.h"
#include "VersionRegistry.h"
#include <QFutureWatcher>
#include <QObject>

class VersionDeletionManager : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(int status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString message READ message NOTIFY statusChanged)
    Q_PROPERTY(QString failureDetails READ failureDetails NOTIFY statusChanged)
    Q_PROPERTY(QVariantList steps READ steps NOTIFY progressChanged)

public:
    explicit VersionDeletionManager(const QString &appDir, QObject *parent = nullptr);
    ~VersionDeletionManager() override;
    bool busy() const { return m_busy; }
    int status() const { return m_status; }
    QString message() const { return m_message; }
    QString failureDetails() const { return m_failureDetails; }
    QVariantList steps() const { return m_steps; }
    void removeVersion(const VersionInfo &version);
    void reset();

signals:
    void busyChanged();
    void statusChanged();
    void progressChanged();
    void contentsChanged(bool changed);

private:
    void updateProgress(const QString &phase, const QString &message, int status, qint64 completed, qint64 total);
    QString m_appDir;
    VersionInfo m_version;
    QFutureWatcher<OperationResult> m_watcher;
    bool m_busy = false;
    int m_status = 0;
    QString m_message;
    QString m_failureDetails;
    QString m_phase;
    QVariantList m_steps;
};
