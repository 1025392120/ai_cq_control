#include "VersionRuntimeInspector.h"
#include "ProcessLauncher.h"
#include "VersionClientLauncher.h"

#include <QDir>
#include <QFileInfo>

namespace {
QString normalized(const QString &path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(path)).toCaseFolded();
}
}

bool VersionRuntimeInspector::serverRunning(const VersionInfo &version, QString *error)
{
    error->clear();
    if (!QDir::isAbsolutePath(version.serverDir) || version.serverExe.isEmpty())
        return false;
    return !ProcessLauncher::runningExecutable(version.serverDir,
        {QFileInfo(version.serverExe).fileName(), QStringLiteral("M2Server.exe"), QStringLiteral("DBServer.exe"),
         QStringLiteral("LoginSrv.exe"), QStringLiteral("RunGate.exe"), QStringLiteral("LoginGate.exe"),
         QStringLiteral("SelGate.exe"), QStringLiteral("LogServer.exe")}, error).isEmpty();
}

VersionRuntimeInspector::ClientState VersionRuntimeInspector::clientState(const VersionInfo &version)
{
    ClientState state;
    if (!QDir::isAbsolutePath(version.package))
        return state;
    state.client = !ProcessLauncher::runningClient(VersionClientLauncher::directory(version),
        {QFileInfo(version.clientExe).fileName(), QStringLiteral("bluem2_client.dat")}, &state.error).isEmpty();
    if (QDir::isAbsolutePath(version.remoteLauncher)) {
        QString remoteError;
        state.remote = !ProcessLauncher::runningExecutable(version.remoteLauncher, &remoteError).isEmpty();
        if (!remoteError.isEmpty()) state.error += QLatin1Char('\n') + remoteError;
    }
    return state;
}

bool VersionRuntimeInspector::sameServer(const VersionInfo &first, const VersionInfo &second)
{
    return normalized(first.serverDir) == normalized(second.serverDir);
}

bool VersionRuntimeInspector::sameClient(const VersionInfo &first, const VersionInfo &second)
{
    return normalized(VersionClientLauncher::directory(first)) == normalized(VersionClientLauncher::directory(second))
        && normalized(first.remoteLauncher) == normalized(second.remoteLauncher);
}
