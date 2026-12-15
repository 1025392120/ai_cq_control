#include "VersionSwitchCoordinator.h"
#include "RemoteLauncherManager.h"
#include "ServerManager.h"
#include "VersionClientLauncher.h"
#include "VersionRuntimeInspector.h"

#include <QDir>
#include <QTimer>
#include <utility>

VersionSwitchCoordinator::VersionSwitchCoordinator(ServerManager &server, RemoteLauncherManager &remote)
    : m_server(server), m_remote(remote)
{
}

QString VersionSwitchCoordinator::kindName() const
{
    return m_kind == Kind::Server ? tr("服务端") : tr("客户端及远程登录器");
}

bool VersionSwitchCoordinator::running(const VersionInfo &version, QString *error) const
{
    if (m_kind == Kind::Server) return VersionRuntimeInspector::serverRunning(version, error);
    const auto state = VersionRuntimeInspector::clientState(version);
    *error = state.error;
    return state.running();
}

void VersionSwitchCoordinator::prepareServer(const VersionInfo &target, const QVector<VersionInfo> &versions,
                                            Progress progress, Completion done)
{
    prepare(Kind::Server, target, versions, std::move(progress), std::move(done));
}

void VersionSwitchCoordinator::prepareClient(const VersionInfo &target, const QVector<VersionInfo> &versions,
                                            Progress progress, Completion done)
{
    prepare(Kind::Client, target, versions, std::move(progress), std::move(done));
}

void VersionSwitchCoordinator::prepare(Kind kind, const VersionInfo &target, const QVector<VersionInfo> &versions,
                                      Progress progress, Completion done)
{
    if (m_done) {
        done({false, tr("另一个版本切换操作尚未完成。")});
        return;
    }
    m_kind = kind;
    m_progress = std::move(progress);
    m_done = std::move(done);
    m_pending.clear();
    // 先核实所有候选路径，检查失败时不执行部分关闭，也不按同名进程批量结束。
    for (const VersionInfo &candidate : versions) {
        if (kind == Kind::Server ? VersionRuntimeInspector::sameServer(candidate, target)
                                 : VersionRuntimeInspector::sameClient(candidate, target)) continue;
        QString error;
        const bool alive = running(candidate, &error);
        if (!error.isEmpty()) {
            finish({false, tr("无法确认版本“%1”的%2运行状态，本次未启动所选版本。\n%3\n%4")
                .arg(candidate.name, kindName(), QDir::toNativeSeparators(candidate.package), error)});
            return;
        }
        if (alive) m_pending.append(candidate);
    }
    stopNext();
}

void VersionSwitchCoordinator::stopNext()
{
    if (m_pending.isEmpty()) {
        finish({true, tr("其他版本已退出，可以启动所选版本。")});
        return;
    }
    m_current = m_pending.takeFirst();
    QString error;
    const bool alive = running(m_current, &error);
    if (!error.isEmpty()) { fail(error); return; }
    if (!alive) { stopNext(); return; }
    if (m_progress) m_progress(tr("正在关闭原版本“%1”的%2，关闭成功后启动所选版本…").arg(m_current.name, kindName()));
    if (m_kind == Kind::Server) {
        m_server.run(m_current.serverExe, false, [this](const OperationResult &result) { stopped(result); });
        return;
    }
    const auto state = VersionRuntimeInspector::clientState(m_current);
    if (!state.error.isEmpty()) { fail(state.error); return; }
    if (state.client) {
        m_remote.stop(VersionClientLauncher::directory(m_current), true, [this](const OperationResult &result) {
            if (!result.success) { fail(result.message); return; }
            stopRemote();
        });
    } else stopRemote();
}

void VersionSwitchCoordinator::stopRemote()
{
    const auto state = VersionRuntimeInspector::clientState(m_current);
    if (!state.error.isEmpty()) { fail(state.error); return; }
    if (state.remote) m_remote.stop(m_current.remoteLauncher, false, [this](const OperationResult &result) { stopped(result); });
    else stopped({true, QString()});
}

void VersionSwitchCoordinator::stopped(const OperationResult &result)
{
    if (!result.success) { fail(result.message); return; }
    m_exitClock.start();
    verifyStopped();
}

void VersionSwitchCoordinator::verifyStopped()
{
    QString error;
    const bool alive = running(m_current, &error);
    if (!error.isEmpty()) { fail(error); return; }
    if (alive) {
        if (m_exitClock.elapsed() >= 8000) { fail(tr("关闭操作已返回，但该版本仍有进程未退出，等待退出超时。")); return; }
        QTimer::singleShot(150, this, [this] { verifyStopped(); });
        return;
    }
    if (m_progress) m_progress(tr("原版本“%1”的%2已关闭，正在准备所选版本…").arg(m_current.name, kindName()));
    stopNext();
}

void VersionSwitchCoordinator::fail(const QString &reason)
{
    const QString path = m_kind == Kind::Server ? m_current.serverExe : VersionClientLauncher::directory(m_current);
    finish({false, tr("原版本“%1”的%2关闭失败，未启动所选版本。\n%3\n%4")
        .arg(m_current.name, kindName(), QDir::toNativeSeparators(path), reason)});
}

void VersionSwitchCoordinator::finish(const OperationResult &result)
{
    auto done = std::move(m_done);
    m_done = {};
    m_progress = {};
    m_pending.clear();
    done(result);
}
