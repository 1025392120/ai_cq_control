#pragma once

#include "FileOperations.h"
#include "VersionRegistry.h"

#include <QElapsedTimer>
#include <QObject>
#include <functional>

class RemoteLauncherManager;
class ServerManager;

// 只负责关闭冲突版本并核实退出；所选版本的配置、启动仍使用原有流程。
class VersionSwitchCoordinator : public QObject {
    Q_OBJECT
public:
    using Completion = std::function<void(const OperationResult &)>;
    using Progress = std::function<void(const QString &)>;
    VersionSwitchCoordinator(ServerManager &server, RemoteLauncherManager &remote);
    void prepareServer(const VersionInfo &target, const QVector<VersionInfo> &versions, Progress progress, Completion done);
    void prepareClient(const VersionInfo &target, const QVector<VersionInfo> &versions, Progress progress, Completion done);

private:
    enum class Kind { Server, Client };
    void prepare(Kind kind, const VersionInfo &target, const QVector<VersionInfo> &versions, Progress progress, Completion done);
    bool running(const VersionInfo &version, QString *error) const;
    void stopNext();
    void stopRemote();
    void stopped(const OperationResult &result);
    void verifyStopped();
    void finish(const OperationResult &result);
    void fail(const QString &reason);
    QString kindName() const;

    ServerManager &m_server;
    RemoteLauncherManager &m_remote;
    Kind m_kind = Kind::Server;
    QVector<VersionInfo> m_pending;
    VersionInfo m_current;
    QElapsedTimer m_exitClock;
    Progress m_progress;
    Completion m_done;
};
