#include "gamecontroller.h"
#include "OperationLogger.h"
#include "VersionClientLauncher.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QSettings>
#include <QtConcurrentRun>

GameController::GameController(QObject *parent)
    : QObject(parent), m_appDir(QCoreApplication::applicationDirPath()), m_registry(m_appDir),
      m_server(m_process), m_remoteLauncher(m_process), m_clientLauncher(m_process),
      m_patch(m_appDir, m_registry.clientDir())
{
    connect(&m_patchWatcher, &QFutureWatcher<OperationResult>::finished, this, [this]() {
        const OperationResult result = m_patchWatcher.result();
        m_patchResult = result.message;
        refreshPatchStatus();
        m_patchRunning = false;
        setBusy(false);
        emit operationFinished(result.success, m_patchAction, result.message);
    });
    connect(&m_pathWatcher, &QFutureWatcher<PathReplacementResult>::finished, this, [this]() {
        const PathReplacementResult result = m_pathWatcher.result();
        m_pathReport = result.report;
        emit pathReportChanged();
        refreshPathInspection();
        setBusy(false);
        emit operationFinished(result.operation.success, QStringLiteral("路径替换"), result.operation.message);
    });
    connect(&m_serverPreparationWatcher, &QFutureWatcher<PathReplacementResult>::finished, this, [this]() {
        const auto result = m_serverPreparationWatcher.result();
        m_pathReport = result.report;
        emit pathReportChanged();
        refreshPathInspection();
        if (!result.operation.success || m_pathInspection.status != 1) {
            finishLaunch(m_serverStart, QStringLiteral("server"), QStringLiteral("启动服务端"), selectedVersion(),
                         {false, QStringLiteral("启动前路径检查未通过，服务端未启动。\n") +
                             (result.operation.success ? m_pathInspection.message : result.operation.message)});
            return;
        }
        runConfiguredServer(true);
    });
    connect(&m_versionClientWatcher, &QFutureWatcher<OperationResult>::finished, this, [this]() {
        const OperationResult result = m_versionClientWatcher.result();
        const QString category = QStringLiteral("version_client");
        const QString name = selectedVersion();
        if (result.success)
            launchUpdate(m_clientStop, 0, QStringLiteral("等待关闭"));
        finishLaunch(m_versionClient, category, QStringLiteral("启动客户端"), name, result);
        if (result.success)
            emit versionClientStarted(OperationLogger(m_appDir, category, name).withPath(
                name + QLatin1Char('\n') + result.message));
    });
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("AutoPy"), QStringLiteral("GameCenterControl"));
    m_selected = settings.value(QStringLiteral("combinedVersion")).toString();
    connect(&m_extractionWatcher, &QFutureWatcher<OperationResult>::finished, this, [this]() {
        const OperationResult result = m_extractionWatcher.result();
        setBusy(false);
        m_extractionStatus = result.success ? 2 : 3;
        m_extractionMessage = result.success ? QStringLiteral("客户端准备成功：原始客户端已解压并验证")
                                             : QStringLiteral("客户端准备失败：") + result.message;
        emit extractionChanged();
        reloadVersions();
        if (!result.success) {
            m_versionMessage = result.message;
            emit versionsChanged();
        } else {
            for (int i = 1; i < m_choices.size(); ++i) {
                if (m_choices.at(i).toMap().value(QStringLiteral("id")).toString() == m_extractingId) {
                    selectVersion(i);
                    break;
                }
            }
        }
        OperationLogger(m_appDir, QStringLiteral("version")).write(QStringLiteral("自动解压"), result.message);
        emit operationFinished(result.success, QStringLiteral("自动解压版本"), result.message);
    });
    if (!QFileInfo::exists(m_registry.configPath())) {
        QByteArray defaults;
        QString error;
        if (!FileOperations::read(QStringLiteral(":/config/combined_versions.json"), &defaults, &error) ||
            !FileOperations::write(m_registry.configPath(), defaults, &error))
            OperationLogger(m_appDir, QStringLiteral("version")).write(QStringLiteral("配置初始化失败"), error);
    }
    resetLaunchStatus();
    reloadVersions();
    refreshPatchStatus();
}

GameController::~GameController()
{
    m_extractionWatcher.waitForFinished();
    m_patchWatcher.waitForFinished();
    m_pathWatcher.waitForFinished();
    m_serverPreparationWatcher.waitForFinished();
    m_versionClientWatcher.waitForFinished();
}

const VersionInfo *GameController::version() const
{
    return m_registry.find(m_selected);
}

int GameController::versionIndex() const
{
    if (version()) {
        for (int i = 1; i < m_choices.size(); ++i) {
            if (m_choices.at(i).toMap().value(QStringLiteral("id")).toString() == m_selected)
                return i;
        }
    }
    return 0;
}

QString GameController::selectedVersion() const
{
    const auto *selected = version();
    return selected ? selected->name : QString();
}

QString GameController::gameCenterDir() const
{
    const auto *selected = version();
    return selected ? QDir::toNativeSeparators(selected->serverDir) : QString();
}

QString GameController::gameCenterExe() const
{
    const auto *selected = version();
    return selected ? QDir::toNativeSeparators(selected->serverExe) : QString();
}

QString GameController::patchDir() const
{
    const auto *selected = version();
    return selected ? QDir::toNativeSeparators(selected->patchDir) : QString();
}

QString GameController::remoteLauncher() const
{
    const auto *selected = version();
    return selected ? QDir::toNativeSeparators(selected->remoteLauncher) : QString();
}

QString GameController::clientDir() const
{
    return QDir::toNativeSeparators(m_registry.clientDir());
}

QString GameController::clientExe() const
{
    const auto *selected = version();
    return selected ? QDir::toNativeSeparators(QDir(m_registry.clientDir()).filePath(selected->clientExe))
                    : QString();
}

QString GameController::versionClientDir() const
{
    const auto *selected = version();
    return selected ? QDir::toNativeSeparators(VersionClientLauncher::directory(*selected)) : QString();
}

QString GameController::versionClientExe() const
{
    const auto *selected = version();
    return selected ? QDir::toNativeSeparators(QDir(VersionClientLauncher::directory(*selected)).filePath(selected->clientExe))
                    : QString();
}

QString GameController::patchStatus() const
{
    if (!m_patchState.error.isEmpty())
        return m_patchState.error;
    if (m_patchState.pending)
        return QStringLiteral("有未完成的补丁事务，请执行恢复。");
    return m_patchState.name.isEmpty() ? QStringLiteral("未安装")
                                       : QStringLiteral("已安装 %1").arg(m_patchState.name);
}

void GameController::reloadVersions()
{
    if (busy())
        return;
    const OperationLogger log(m_appDir, QStringLiteral("version"), selectedVersion());
    log.write(QStringLiteral("开始刷新"), m_registry.configPath());
    QString error;
    if (m_registry.reload(&error)) {
        if (!version())
            m_selected.clear();
        m_versionMessage.clear();
        resetLaunchStatus();
        m_pathReport.clear();
        emit pathReportChanged();
        m_choices = m_registry.choices();
        log.write(QStringLiteral("成功"), QStringLiteral("已读取 %1 个配置项。").arg(m_choices.size() - 1));
        for (const auto &row : m_choices) {
            const QVariantMap item = row.toMap();
            const QString details = item.value(QStringLiteral("details")).toString();
            if (!details.isEmpty())
                log.write(QStringLiteral("版本状态"), item.value(QStringLiteral("name")).toString() + QLatin1Char('\n') + details);
        }
    } else {
        m_versionMessage = log.withPath(error);
        log.write(QStringLiteral("失败"), error);
    }
    if (m_choices.isEmpty())
        m_choices = m_registry.choices();
    emit versionsChanged();
    emit selectionChanged();
    refreshPathInspection();
}

void GameController::selectVersion(int index)
{
    if (busy() || index < 0 || index >= m_choices.size())
        return;
    const QVariantMap item = m_choices.at(index).toMap();
    if (!item.value(QStringLiteral("selectable")).toBool())
        return;
    const QString id = item.value(QStringLiteral("id")).toString();
    const VersionInfo *candidate = m_registry.find(id);
    if (candidate && (candidate->awaitingExtraction || m_registry.clientNeedsPreparation())) {
        m_extractingId = id;
        m_versionMessage = m_registry.clientNeedsPreparation()
            ? QStringLiteral("正在准备原始客户端和 %1，首次解压可能需要较长时间，请稍候……").arg(candidate->name)
            : QStringLiteral("正在解压 %1，请稍候……").arg(candidate->name);
        m_extractionStatus = 1;
        m_extractionMessage = m_versionMessage;
        emit extractionChanged();
        setBusy(true, true);
        emit versionsChanged();
        VersionRegistry registry = m_registry;
        m_extractionWatcher.setFuture(QtConcurrent::run([registry, id]() mutable {
            QString error;
            const bool success = registry.prepareClient(&error) && registry.extractVersion(id, &error);
            return OperationResult{success, success ? QStringLiteral("原始客户端和所选版本已准备完成。") : error};
        }));
        return;
    }
    if (m_selected == id || (!id.isEmpty() && !m_registry.find(id)))
        return;
    m_selected = id;
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("AutoPy"), QStringLiteral("GameCenterControl"));
    settings.setValue(QStringLiteral("combinedVersion"), m_selected);
    resetLaunchStatus();
    m_pathReport.clear();
    emit selectionChanged();
    emit pathReportChanged();
    refreshPathInspection();
    const OperationLogger log(m_appDir, QStringLiteral("version"), selectedVersion());
    log.write(QStringLiteral("选择版本"), gameCenterDir());
}

void GameController::refreshPathInspection()
{
    const auto *selected = version();
    m_pathInspection = selected ? PathReplacement::inspect(*selected) : PathInspection();
    if (!selected)
        m_pathInspection.message = QStringLiteral("请选择版本以检查配置路径。");
    emit pathInspectionChanged();
}

const VersionInfo *GameController::requireVersion(const QString &category, const QString &operation)
{
    const VersionInfo *selected = version();
    if (!selected) {
        const OperationLogger log(m_appDir, category);
        const QString message = QStringLiteral("请先选择一个可用版本。");
        log.write(QStringLiteral("失败"), operation + QLatin1Char('\n') + message);
        emit operationFinished(false, operation, log.withPath(message));
    }
    return selected;
}

void GameController::resetLaunchStatus()
{
    m_serverStart = {0, QStringLiteral("等待启动")};
    m_serverStop = {0, QStringLiteral("等待关闭")};
    m_remote = {0, QStringLiteral("等待启动")};
    m_client = {0, QStringLiteral("等待启动")};
    m_versionClient = {0, QStringLiteral("等待启动")};
    m_clientStop = {0, QStringLiteral("等待关闭")};
    emit launchChanged();
}

void GameController::setBusy(bool busy, bool fileOperation)
{
    m_busy = busy;
    m_fileOperation = fileOperation;
    emit busyChanged();
}

void GameController::launchUpdate(State &state, int status, const QString &message)
{
    state.status = status;
    state.message = message;
    emit launchChanged();
}

void GameController::finishLaunch(State &state, const QString &category, const QString &action,
                                  const QString &name, const OperationResult &result)
{
    const OperationLogger log(m_appDir, category, name);
    log.write(result.success ? QStringLiteral("成功") : QStringLiteral("失败"), action + QLatin1Char('\n') + result.message);
    const QString heading = action + (result.success ? QStringLiteral("成功") : QStringLiteral("失败"));
    const QString summary = heading + QStringLiteral("  ·  ") + log.path();
    launchUpdate(state, result.success ? 2 : 3, summary);
    setBusy(false);
    emit operationFinished(result.success, heading, log.withPath(name + QLatin1Char('\n') + result.message));
}

void GameController::startGameCenter()
{
    runServer(true);
}

void GameController::stopGameCenter()
{
    runServer(false);
}

void GameController::runServer(bool start)
{
    if (busy())
        return;
    const QString category = QStringLiteral("server");
    const QString action = start ? QStringLiteral("启动服务端") : QStringLiteral("关闭服务端");
    const auto *selected = requireVersion(category, action);
    if (!selected)
        return;
    const QString name = selected->name;
    const QString exe = selected->serverExe;
    const OperationLogger log(m_appDir, category, name);
    log.write(QStringLiteral("开始"), action + QLatin1Char('\n') + QDir::toNativeSeparators(exe));
    if (start) {
        const VersionInfo copy = *selected;
        const QString appDir = m_appDir;
        setBusy(true, true);
        launchUpdate(m_serverStart, 1, QStringLiteral("正在检查并修正所选版本的服务端路径…"));
        m_serverPreparationWatcher.setFuture(QtConcurrent::run([appDir, copy]() {
            return PathReplacement::run(appDir, copy);
        }));
        return;
    }
    runConfiguredServer(false);
}

void GameController::runConfiguredServer(bool start)
{
    const auto *selected = version();
    const QString category = QStringLiteral("server");
    const QString action = start ? QStringLiteral("启动服务端") : QStringLiteral("关闭服务端");
    const QString name = selected->name;
    const QString exe = selected->serverExe;
    setBusy(true);
    launchUpdate(start ? m_serverStart : m_serverStop, 1, action + QStringLiteral("中…"));
    m_server.run(exe, start, [this, start, category, action, name](const OperationResult &result) {
        if (result.success)
            launchUpdate(start ? m_serverStop : m_serverStart, 0,
                         start ? QStringLiteral("等待关闭") : QStringLiteral("等待启动"));
        finishLaunch(start ? m_serverStart : m_serverStop, category, action, name, result);
    });
}

void GameController::startPServer()
{
    if (busy())
        return;
    const QString category = QStringLiteral("remote_launcher");
    const QString action = QStringLiteral("启动远程登录器");
    const auto *selected = requireVersion(category, action);
    if (!selected)
        return;
    const QString name = selected->name;
    const QString exe = selected->remoteLauncher;
    const OperationLogger log(m_appDir, category, name);
    log.write(QStringLiteral("开始"), QDir::toNativeSeparators(exe));
    setBusy(true);
    launchUpdate(m_remote, 1, QStringLiteral("正在检查并启动远程登录器…"));
    m_remoteLauncher.start(exe, [this, category, action, name](const OperationResult &result) {
        finishLaunch(m_remote, category, action, name, result);
        launchUpdate(m_remote, result.success ? 2 : 3, result.message);
    });
}

void GameController::startPatchedClient()
{
    if (busy())
        return;
    const QString category = QStringLiteral("client");
    const QString action = QStringLiteral("启动客户端");
    const auto *selected = requireVersion(category, action);
    if (!selected)
        return;
    const QString name = selected->name;
    const OperationLogger log(m_appDir, category, name);
    log.write(QStringLiteral("开始"), clientExe());
    setBusy(true);
    launchUpdate(m_client, 1, QStringLiteral("正在启动客户端…"));
    m_clientLauncher.start(m_appDir, m_registry.clientDir(), *selected,
                           [this, category, action, name](const OperationResult &result) {
        finishLaunch(m_client, category, action, name, result);
    });
}

void GameController::refreshPatchStatus()
{
    m_patchState = m_patch.status();
    emit patchChanged();
}

void GameController::startVersionClient()
{
    startClient();
}

void GameController::startClient()
{
    if (busy())
        return;
    const QString category = QStringLiteral("version_client");
    const auto *selected = requireVersion(category, QStringLiteral("启动客户端"));
    if (!selected)
        return;
    const VersionInfo copy = *selected;
    const QString base = m_registry.clientDir();
    const QString appDir = m_appDir;
    const QString path = VersionClientLauncher::directory(copy);
    OperationLogger(appDir, category, copy.name).write(QStringLiteral("开始"), QDir::toNativeSeparators(path));
    setBusy(true, true);
    launchUpdate(m_versionClient, 1, QStringLiteral("正在等待远程登录器…"));
    launchUpdate(m_remote, 1, QStringLiteral("正在检查并启动远程登录器…"));
    m_remoteLauncher.start(copy.remoteLauncher, [this, appDir, base, copy, path, category](const OperationResult &result) {
        OperationLogger(appDir, QStringLiteral("remote_launcher"), copy.name).write(
            result.success ? QStringLiteral("成功") : QStringLiteral("失败"), result.message);
        launchUpdate(m_remote, result.success ? 2 : 3, result.message);
        if (!result.success) {
            finishLaunch(m_versionClient, category, QStringLiteral("启动客户端"), copy.name,
                         {false, QStringLiteral("远程登录器启动失败，客户端未启动。\n") + result.message});
            return;
        }
        launchUpdate(m_versionClient, 1, QFileInfo::exists(path) ? QStringLiteral("正在启动已有客户端…")
                                                                : QStringLiteral("正在生成版本客户端，请稍候…"));
        m_versionClientWatcher.setFuture(QtConcurrent::run([appDir, base, copy]() {
            return VersionClientLauncher::start(appDir, base, copy);
        }));
    });
}

void GameController::stopClient()
{
    if (busy())
        return;
    const QString category = QStringLiteral("version_client");
    const auto *selected = requireVersion(category, QStringLiteral("关闭客户端"));
    if (!selected)
        return;
    const VersionInfo copy = *selected;
    setBusy(true);
    launchUpdate(m_clientStop, 1, QStringLiteral("正在关闭客户端…"));
    launchUpdate(m_remote, 1, QStringLiteral("等待客户端关闭后关闭远程登录器…"));
    m_remoteLauncher.stop(VersionClientLauncher::directory(copy), true,
                         [this, copy, category](const OperationResult &clientResult) {
        OperationLogger(m_appDir, category, copy.name).write(
            clientResult.success ? QStringLiteral("成功") : QStringLiteral("失败"), clientResult.message);
        launchUpdate(m_clientStop, clientResult.success ? 2 : 3,
                     QStringLiteral("客户端关闭%1：%2").arg(clientResult.success ? QStringLiteral("成功") : QStringLiteral("失败"), clientResult.message));
        if (clientResult.success)
            launchUpdate(m_versionClient, 0, QStringLiteral("客户端已关闭"));
        launchUpdate(m_remote, 1, QStringLiteral("正在关闭远程登录器…"));
        m_remoteLauncher.stop(copy.remoteLauncher, false, [this, copy, clientResult](const OperationResult &remoteResult) {
            OperationLogger(m_appDir, QStringLiteral("remote_launcher"), copy.name).write(
                remoteResult.success ? QStringLiteral("成功") : QStringLiteral("失败"), remoteResult.message);
            launchUpdate(m_remote, remoteResult.success ? 2 : 3,
                         QStringLiteral("远程登录器关闭%1：%2").arg(remoteResult.success ? QStringLiteral("成功") : QStringLiteral("失败"), remoteResult.message));
            setBusy(false);
            emit operationFinished(clientResult.success && remoteResult.success, QStringLiteral("关闭客户端"),
                                   copy.name + QLatin1Char('\n') + m_clientStop.message + QLatin1Char('\n') + m_remote.message);
        });
    });
}

void GameController::runPatch(const QString &action,
                              std::function<OperationResult(const PatchManager::Progress &)> job)
{
    if (busy())
        return;
    m_patchAction = action;
    m_patchProgress = 0;
    m_patchResult = QStringLiteral("正在准备…");
    m_patchRunning = true;
    setBusy(true, true);
    emit patchChanged();
    m_patchWatcher.setFuture(QtConcurrent::run([this, job]() {
        return job([this](int current, int total, const QString &file) {
            QMetaObject::invokeMethod(this, [this, current, total, file]() {
                m_patchProgress = total ? 100 * current / total : 0;
                m_patchResult = file;
                emit patchChanged();
            }, Qt::QueuedConnection);
        });
    }));
}

void GameController::installPatch()
{
    if (busy())
        return;
    const QString action = QStringLiteral("安装所选补丁");
    const auto *selected = requireVersion(QStringLiteral("patch"), action);
    if (!selected)
        return;
    const VersionInfo copy = *selected;
    runPatch(action, [this, copy](const PatchManager::Progress &progress) {
        return m_patch.install(copy, progress);
    });
}

void GameController::uninstallPatch()
{
    runPatch(QStringLiteral("卸载当前补丁"), [this](const PatchManager::Progress &progress) {
        return m_patch.uninstall(progress);
    });
}

void GameController::recoverPatch()
{
    runPatch(QStringLiteral("恢复补丁事务"), [this](const PatchManager::Progress &progress) {
        return m_patch.recover(progress);
    });
}

void GameController::replacePaths()
{
    if (busy())
        return;
    const auto *selected = requireVersion(QStringLiteral("path_replacement"), QStringLiteral("路径替换"));
    if (!selected)
        return;
    const VersionInfo copy = *selected;
    const QString appDir = m_appDir;
    m_pathReport = QStringLiteral("正在检查 %1的服务端配置…").arg(copy.name);
    emit pathReportChanged();
    setBusy(true, true);
    m_pathWatcher.setFuture(QtConcurrent::run([appDir, copy]() {
        return PathReplacement::run(appDir, copy);
    }));
}
