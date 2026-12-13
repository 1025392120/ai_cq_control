#pragma once

#include "ProcessLauncher.h"

#include <QObject>

// Configuration is an independent operation; this class never starts/stops a server.
class GameCenterConfigurator : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(int status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusChanged)

public:
    explicit GameCenterConfigurator(const QString &appDir, QObject *parent = nullptr);
    ~GameCenterConfigurator() override;
    bool busy() const { return m_busy; }
    int status() const { return m_status; }
    QString statusMessage() const { return m_message; }
    void configure(const QString &exe, const QString &versionName, qint64 controllerPid = 0);
    void reset();
    void skip();

signals:
    void busyChanged();
    void statusChanged();
    void completed(bool success, const QString &message);

private:
    void finish(const QString &versionName, const OperationResult &result);

    const QString m_appDir;
    ProcessLauncher m_launcher;
    bool m_busy = false;
    int m_status = 0;
    QString m_message;
};
