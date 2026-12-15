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
    : QObject(parent), m_appDir(QCoreApplication::applicationDirPath()), m_launchTools(m_appDir), m_registry(m_appDir), m_versionDeletion(m_appDir),
      m_server(m_process), m_gameCenterConfiguration(m_appDir),
      m_remoteLauncher(m_process), m_clientLauncher(m_process), m_versionSwitch(m_server, m_remoteLauncher),
      m_patch(m_appDir, m_registry.clientDir())
{
    initializeVersionDeletion();
    connect(this, &GameController::busyChanged, this, &GameController::reextractAvailabilityChanged);
    connect(this, &GameController::selectionChanged, this, &GameController::reextractAvailabilityChanged);
    connect(this, &GameController::versionsChanged, this, &GameController::reextractAvailabilityChanged);
    connect(this, &GameController::pathInspectionChanged, this, &GameController::reextractAvailabilityChanged);
    connect(&m_launchTools, &LaunchToolsManager::busyChanged, this, &GameController::busyChanged);
    connect(&m_gameCenterConfiguration, &GameCenterConfigurator::busyChanged,
            this, &GameController::busyChanged);
    connect(&m_gameCenterConfiguration, &GameCenterConfigurator::completed, this,
            [this](bool success, const QString &message) {
        finishGameCenterConfiguration(success, message);
    });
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
        updatePathReport(result);
        refreshPathInspection();
        if (m_selectingVersion) {
            const bool success = result.operation.success && m_pathInspection.status == 1;
            finishVersionSelection(success, (success ? QStringLiteral("自动路径配置成功：\n")
                : QStringLiteral("自动路径配置完成，存在失败文件：\n")) + result.operation.message);
            return;
        }
        setBusy(false);
        emit operationFinished(result.operation.success, QStringLiteral("路径替换"), result.operation.message);
    });
    connect(&m_serverPreparationWatcher, &QFutureWatcher<PathReplacementResult>::finished, this, [this]() {
        const auto result = m_serverPreparationWatcher.result();
        updatePathReport(result);
        refreshPathInspection();
        if (!result.operation.success || m_pathInspection.status != 1) {
            // 路径替换是独立操作，其结果不再作为服务端启动的前置条件。
            OperationLogger(m_appDir, QStringLiteral("server"), selectedVersion()).write(
                QStringLiteral("路径替换提示，继续启动服务端"),
                result.operation.success ? m_pathInspection.message : result.operation.message);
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
    m_autoConfigureGameCenter = settings.value(QStringLiteral("startup/autoConfigureGameCenter"), true).toBool();
    loadNavigationSettings();
    connect(&m_extractionWatcher, &QFutureWatcher<OperationResult>::finished, this, [this]() {
        const OperationResult result = m_extractionWatcher.result();
        m_extractionStatus = result.success ? 2 : 3;
        m_extractionMessage = result.success ? QStringLiteral("版本解压及客户端准备完成。")
                                             : QStringLiteral("版本准备失败：") + result.message;
        emit extractionChanged();
        OperationLogger(m_appDir, QStringLiteral("version")).write(QStringLiteral("自动解压"), result.message);
        if (!result.success) {
            QString error;
            if (m_registry.reload(&error, false)) {
                m_choices = m_registry.choices();
                emit versionsChanged();
                emit selectionChanged();
                refreshPathInspection();
            }
            finishVersionSelection(false, QStringLiteral("自动解压失败，未执行路径配置：") + result.message);
            return;
        }
        // 解压后刷新实际目录，保持忙碌状态直到路径检查和配置全部完成。
        QString error;
        if (!m_registry.reload(&error)) {
            finishVersionSelection(false, QStringLiteral("解压完成，但刷新版本失败：") + error);
            return;
        }
        m_choices = m_registry.choices();
        emit versionsChanged();
        applyVersionSelection(m_extractingId);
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
    // 先断开环境安装的异步回调，防止成员析构期间继续更新控制器状态。
    for (auto *process : m_serverIdLauncher.findChildren<QProcess *>()) {
        process->disconnect();
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(1000);
        }
    }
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
    m_versionDeletion.reset();
    // 刷新操作先关闭进度和失败详情，即使随后读取版本配置失败也不保留旧错误区域。
    m_preparationSteps.clear();
    m_preparationFailure.clear();
    m_preparationPhase.clear();
    m_reextractOperation = false;
    m_versionSelection = {};
    emit preparationProgressChanged();
    emit versionSelectionChanged();
    const OperationLogger log(m_appDir, QStringLiteral("version"), selectedVersion());
    log.write(QStringLiteral("开始刷新"), m_registry.configPath());
    QString error;
    if (m_registry.reload(&error)) {
        if (!version() && !m_selected.isEmpty()) {
            m_selected.clear();
            QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                               QStringLiteral("AutoPy"), QStringLiteral("GameCenterControl"));
            settings.remove(QStringLiteral("combinedVersion"));
        }
        m_versionMessage.clear();
        resetLaunchStatus();
        m_pathReport.clear();
        m_pathReportHtml.clear();
        m_pathResults.clear();
        m_pathOperation = {};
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
    if (!id.isEmpty() && !candidate)
        return;
    if (id != m_selected && m_launchTools.hasOpenFilters()) {
        setBusy(true, true);
        m_launchTools.closeFilters([this, index](const OperationResult &result) {
            setBusy(false);
            if (result.success)
                selectVersion(index);
            else
                emit operationFinished(false, QStringLiteral("切换版本失败"), result.message);
        });
        return;
    }
    m_extractionStatus = 0;
    m_versionDeletion.reset();
    m_preparationFailure.clear();
    m_preparationPhase.clear();
    m_reextractOperation = false;
    m_preparationSteps.clear();
    emit preparationProgressChanged();
    m_extractionMessage.clear();
    emit extractionChanged();
    m_selectingVersion = !id.isEmpty();
    m_versionSelection = {m_selectingVersion ? 1 : 0, m_selectingVersion
        ? QStringLiteral("正在检查所选版本的配置路径…") : QString()};
    emit versionSelectionChanged();
    setBusy(true, true);
    if (candidate && (candidate->awaitingExtraction || m_registry.clientNeedsPreparation())) {
        m_extractingId = id;
        m_extractionMessage = m_registry.clientNeedsPreparation()
            ? QStringLiteral("正在准备原始客户端和 %1，首次解压可能需要较长时间，请稍候……").arg(candidate->name)
            : QStringLiteral("正在解压 %1，请稍候……").arg(candidate->name);
        m_extractionStatus = 1;
        m_versionSelection.message = m_extractionMessage;
        emit versionSelectionChanged();
        emit extractionChanged();
        VersionRegistry registry = m_registry;
        registry.setProgressCallback(preparationProgressCallback());
        m_extractionWatcher.setFuture(QtConcurrent::run([registry, id]() mutable {
            QString error;
            const bool success = registry.prepareClient(&error) && registry.extractVersion(id, &error);
            return OperationResult{success, success ? QStringLiteral("原始客户端和所选版本已准备完成。") : error};
        }));
        return;
    }
    applyVersionSelection(id);
}

bool GameController::canReextractVersion() const
{
    const VersionInfo *selected = version();
    return !busy() && selected && !selected->awaitingExtraction && selected->issues.isEmpty() &&
           selected->archives.size() == 1 && m_pathInspection.status == 1;
}

void GameController::reextractVersion()
{
    if (!canReextractVersion()) return;
    m_versionDeletion.reset();
    m_preparationFailure.clear();
    m_preparationPhase.clear();
    m_reextractOperation = true;
    m_preparationSteps.clear();
    emit preparationProgressChanged();
    updatePreparationProgress(QStringLiteral("precheck"), QStringLiteral("正在检查重新解压的前置条件…"), 1);
    m_versionSelection = {1, QStringLiteral("正在检查重新解压的前置条件…")};
    emit versionSelectionChanged();
    m_pathResults.clear();
    emit pathReportChanged();
    if (m_launchTools.hasOpenFilters()) {
        setBusy(true, true);
        m_launchTools.closeFilters([this](const OperationResult &result) {
            setBusy(false);
            if (result.success) reextractVersion();
            else {
                finishVersionSelection(false, QStringLiteral("操作：关闭当前版本的过滤文件\n原因：") + result.message);
            }
        });
        return;
    }
    const VersionInfo copy = *version();
    QString error;
    const QString running = ProcessLauncher::runningClient(copy.package,
        {QFileInfo(copy.serverExe).fileName(), QFileInfo(copy.remoteLauncher).fileName(), copy.clientExe,
         QStringLiteral("M2Server.exe"), QStringLiteral("RunGate.exe")}, &error);
    if (!running.isEmpty() || !error.isEmpty()) {
        finishVersionSelection(false, QStringLiteral("操作：检查当前版本的运行状态\n目标：%1\n原因：%2")
            .arg(copy.package, !running.isEmpty()
                ? QStringLiteral("当前版本仍有程序运行，请先关闭服务端、客户端和远程登录器。\n运行程序：") + running : error));
        return;
    }
    updatePreparationProgress(QStringLiteral("precheck"), QStringLiteral("重新解压前置检查通过。"), 2, 1, 1);
    m_extractingId = copy.id;
    m_selectingVersion = true;
    m_extractionStatus = 1;
    m_extractionMessage = QStringLiteral("正在校验压缩包并清理 %1，随后重新解压和配置路径…").arg(copy.name);
    m_versionSelection = {1, m_extractionMessage};
    setBusy(true, true);
    emit extractionChanged();
    emit versionSelectionChanged();
    VersionRegistry registry = m_registry;
    registry.setProgressCallback(preparationProgressCallback());
    m_extractionWatcher.setFuture(QtConcurrent::run([registry, copy]() mutable {
        QString error;
        const bool success = registry.reextractVersion(copy.id, &error);
        return OperationResult{success, success ? QStringLiteral("版本内容已清理并重新解压完成。") : error};
    }));
}

VersionRegistry::Progress GameController::preparationProgressCallback()
{
    return [this](const QString &phase, const QString &message, int status, qint64 completed, qint64 total) {
        // 后台删除和解压只发送事实进度，模型更新统一回到界面线程。
        QMetaObject::invokeMethod(this, [this, phase, message, status, completed, total] {
            if (m_selectingVersion) updatePreparationProgress(phase, message, status, completed, total);
        }, Qt::QueuedConnection);
    };
}

void GameController::updatePreparationProgress(const QString &phase, const QString &message, int status,
                                               qint64 completed, qint64 total)
{
    if (status == 1) m_preparationPhase = phase;
    const QVariantMap item{{"phase", phase}, {"message", message}, {"status", status},
                           {"completed", completed}, {"total", total}};
    int index = 0;
    while (index < m_preparationSteps.size() && m_preparationSteps.at(index).toMap().value("phase").toString() != phase) ++index;
    if (index == m_preparationSteps.size()) m_preparationSteps.append(item);
    else {
        if (m_preparationSteps.at(index).toMap() == item) return;
        m_preparationSteps[index] = item;
    }
    emit preparationProgressChanged();
}

void GameController::applyVersionSelection(const QString &id)
{
    if (!id.isEmpty() && !m_registry.find(id)) {
        finishVersionSelection(false, QStringLiteral("所选版本在准备完成后不可用，未执行路径配置。"));
        return;
    }
    m_registry.refreshPathConfiguration(id);
    m_selected = id;
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("AutoPy"), QStringLiteral("GameCenterControl"));
    settings.setValue(QStringLiteral("combinedVersion"), m_selected);
    resetLaunchStatus();
    m_pathReport.clear();
    m_pathReportHtml.clear();
    m_pathResults.clear();
    m_pathOperation = {};
    emit selectionChanged();
    emit pathReportChanged();
    refreshPathInspection();
    const OperationLogger log(m_appDir, QStringLiteral("version"), selectedVersion());
    log.write(QStringLiteral("选择版本"), gameCenterDir());
    if (id.isEmpty()) {
        setBusy(false);
        return;
    }
    if (!m_preparationSteps.isEmpty())
        updatePreparationProgress(QStringLiteral("paths"), QStringLiteral("正在检查并配置所选版本的路径…"), 1);
    if (m_pathInspection.status == 2 || m_pathInspection.status == 3) {
        m_versionSelection.message = QStringLiteral("正在自动配置路径，完成后确认版本选择成功…");
        emit versionSelectionChanged();
        beginPathReplacement(*version());
        return;
    }
    const bool success = m_pathInspection.status == 1;
    m_pathReport = QStringLiteral("版本  %1\n服务端目录  %2\n%3\n\n%4")
        .arg(selectedVersion(), gameCenterDir(), m_pathInspection.paths, m_pathInspection.message);
    m_pathReportHtml = QStringLiteral("<p>%1<br/>%2</p>").arg(selectedVersion().toHtmlEscaped(), gameCenterDir().toHtmlEscaped())
        + m_pathInspection.htmlPaths;
    m_pathResults = m_pathInspection.files;
    m_pathOperation = {success ? 2 : 3, m_pathInspection.message};
    emit pathReportChanged();
    finishVersionSelection(success, success ? QStringLiteral("路径已与当前目录一致，无需替换。")
        : QStringLiteral("自动路径配置失败：") + m_pathInspection.message);
}

void GameController::finishVersionSelection(bool success, const QString &message)
{
    if (!success && !m_preparationSteps.isEmpty()) {
        const QVariantMap phases{{"precheck", QStringLiteral("重新解压前检查")}, {"validate", QStringLiteral("校验压缩包与清理范围")},
            {"cleanupCheck", QStringLiteral("检查版本清理范围")},
            {"delete", QStringLiteral("删除旧文件和目录")}, {"verify", QStringLiteral("复查删除残留")},
            {"extract", QStringLiteral("解压版本")}, {"client", QStringLiteral("准备原始客户端")},
            {"authorization", QStringLiteral("申请管理员权限")}, {"paths", QStringLiteral("配置文件路径替换")}};
        const VersionInfo *target = m_preparationPhase == QStringLiteral("paths") || m_preparationPhase == QStringLiteral("precheck")
            ? version() : m_registry.find(m_extractingId);
        if (!target) target = version();
        m_preparationFailure = QStringLiteral("失败步骤：%1\n版本目录：%2\n详细原因：\n%3")
            .arg(phases.value(m_preparationPhase, QStringLiteral("版本准备")).toString(),
                 target ? QDir::toNativeSeparators(target->package) : QString(), message);
        if (m_preparationPhase == QStringLiteral("paths") && target) {
            for (const QVariant &value : m_pathResults) {
                const QVariantMap file = value.toMap();
                if (file.value("status").toInt() != 3) continue;
                m_preparationFailure += QStringLiteral("\n\n失败文件：%1\n原因：%2")
                    .arg(QDir::toNativeSeparators(QDir(target->serverDir).filePath(file.value("file").toString())),
                         file.value("message").toString());
            }
        }
        // 工具输出使用 Windows 换行，统一为文本控件的换行格式，保证复制出的详情一致。
        m_preparationFailure.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        m_preparationFailure.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    }
    if (!m_preparationSteps.isEmpty()) {
        bool failureReported = false;
        for (int i = 0; i < m_preparationSteps.size(); ++i) {
            QVariantMap item = m_preparationSteps.at(i).toMap();
            if (item.value("status").toInt() != 1) continue;
            item["status"] = success ? 2 : 3;
            if (!success) {
                item["message"] = message;
                failureReported = true;
            }
            else if (item.value("phase").toString() == QStringLiteral("paths")) item["message"] = QStringLiteral("路径配置完成，版本选择成功。");
            m_preparationSteps[i] = item;
        }
        if (!success && !failureReported) updatePreparationProgress(QStringLiteral("result"), message, 3);
        emit preparationProgressChanged();
    }
    m_selectingVersion = false;
    bool hasSuccess = false;
    for (const QVariant &file : m_pathResults)
        hasSuccess = hasSuccess || file.toMap().value(QStringLiteral("status")).toInt() == 2;
    m_versionSelection = {success ? 2 : 3,
        (success ? QStringLiteral("选择版本成功：") : hasSuccess ? QStringLiteral("版本已选择，路径配置部分成功：")
                                                              : QStringLiteral("选择版本失败：")) + message};
    const OperationLogger log(m_appDir, QStringLiteral("version"), selectedVersion());
    log.write(success ? QStringLiteral("成功") : QStringLiteral("失败"), m_versionSelection.message);
    emit versionSelectionChanged();
    setBusy(false);
    emit operationFinished(success, QStringLiteral("选择版本"), log.withPath(m_versionSelection.message));
}

void GameController::refreshPathInspection()
{
    const auto *selected = version();
    m_pathInspection = selected ? PathReplacement::inspect(*selected) : PathInspection();
    if (!selected)
        m_pathInspection.message = QStringLiteral("请选择版本以检查配置路径。");
    emit pathInspectionChanged();
}

void GameController::updatePathReport(const PathReplacementResult &result)
{
    m_pathReport = result.report;
    m_pathReportHtml = result.htmlReport;
    m_pathResults = result.files;
    m_pathOperation = {result.operation.success ? 2 : 3, result.operation.message};
    emit pathReportChanged();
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
    m_gameCenterConfiguration.reset();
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
    const QString summary = (category == QStringLiteral("version_client") && action == QStringLiteral("启动客户端"))
        || (category == QStringLiteral("server") && !result.success)
        ? heading + QStringLiteral("：") + result.message : heading + QStringLiteral("  ·  ") + log.path();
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
    if (start) {
        m_registry.refreshPathConfiguration(m_selected);
        refreshPathInspection();
    }
    const QString category = QStringLiteral("server");
    const QString action = start ? QStringLiteral("启动服务端") : QStringLiteral("关闭服务端");
    const auto *selected = requireVersion(category, action);
    if (!selected) {
        if (!start) launchUpdate(m_serverStop, 3, QStringLiteral("请先选择一个可用版本。"));
        return;
    }
    const QString name = selected->name;
    const QString exe = selected->serverExe;
    const OperationLogger log(m_appDir, category, name);
    if (!start) {
        QString error;
        const QString running = ProcessLauncher::runningExecutable(selected->serverDir,
            {QFileInfo(exe).fileName(), QStringLiteral("M2Server.exe"), QStringLiteral("DBServer.exe"),
             QStringLiteral("LoginSrv.exe"), QStringLiteral("RunGate.exe"), QStringLiteral("LoginGate.exe"),
             QStringLiteral("SelGate.exe"), QStringLiteral("LogServer.exe")}, &error);
        if (!error.isEmpty()) {
            launchUpdate(m_serverStop, 3, QStringLiteral("无法确认当前版本的服务端运行状态：") + error);
            log.write(QStringLiteral("检查失败"), m_serverStop.message);
            emit operationFinished(false, action, m_serverStop.message);
            return;
        }
        if (running.isEmpty()) {
            // 关闭脚本能够打开控制台，因此必须先在入口排除没有目标进程的情况。
            launchUpdate(m_serverStop, 0, QStringLiteral("当前版本没有可关闭的服务端。"));
            launchUpdate(m_serverStart, 0, QStringLiteral("服务端未运行。"));
            log.write(QStringLiteral("跳过"), m_serverStop.message);
            emit operationFinished(true, action, m_serverStop.message);
            return;
        }
    }
    log.write(QStringLiteral("开始"), action + QLatin1Char('\n') + QDir::toNativeSeparators(exe));
    if (start) {
        // 在用户发起本次启动时固定设置，异步检查期间的设置变更只影响下次启动。
        m_configureBeforeStartup = m_autoConfigureGameCenter;
        if (m_configureBeforeStartup)
            m_gameCenterConfiguration.reset();
        else
            m_gameCenterConfiguration.skip();
        const VersionInfo copy = *selected;
        setBusy(true, true);
        beginServerVersionSwitch(copy);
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
    if (start) {
        beginConfiguredStartup(exe, name);
        return;
    }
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
    if (!selected) {
        launchUpdate(m_versionClient, 3, QStringLiteral("启动客户端失败：请先选择一个可用版本。"));
        return;
    }
    const VersionInfo copy = *selected;
    setBusy(true, true);
    beginClientVersionSwitch(copy);
}

void GameController::launchSelectedClient(const VersionInfo &copy)
{
    const QString category = QStringLiteral("version_client");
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

void GameController::toggleItemFilter()
{
    if (!busy()) m_launchTools.toggleItemFilter(version() ? version()->package : QString());
}

void GameController::toggleMonsterFilter()
{
    if (!busy()) m_launchTools.toggleMonsterFilter(version() ? version()->package : QString());
}

void GameController::stopClient()
{
    if (busy())
        return;
    const QString category = QStringLiteral("version_client");
    const auto *selected = requireVersion(category, QStringLiteral("关闭客户端"));
    if (!selected) {
        launchUpdate(m_clientStop, 3, QStringLiteral("请先选择一个可用版本。"));
        return;
    }
    const VersionInfo copy = *selected;
    QString clientError, remoteError;
    const bool clientRunning = !ProcessLauncher::runningClient(VersionClientLauncher::directory(copy),
        {QFileInfo(copy.clientExe).fileName(), QStringLiteral("bluem2_client.dat")}, &clientError).isEmpty();
    const bool remoteRunning = !ProcessLauncher::runningExecutable(copy.remoteLauncher, &remoteError).isEmpty();
    if (!clientError.isEmpty() || !remoteError.isEmpty()) {
        launchUpdate(m_clientStop, 3, QStringLiteral("无法确认当前版本的客户端运行状态：") + clientError + remoteError);
        OperationLogger(m_appDir, category, copy.name).write(QStringLiteral("检查失败"), m_clientStop.message);
        emit operationFinished(false, QStringLiteral("关闭客户端"), m_clientStop.message);
        return;
    }
    if (!clientRunning && !remoteRunning) {
        launchUpdate(m_clientStop, 0, QStringLiteral("当前版本没有可关闭的客户端。"));
        launchUpdate(m_versionClient, 0, QStringLiteral("客户端未运行。"));
        launchUpdate(m_remote, 0, QStringLiteral("远程登录器未运行。"));
        OperationLogger(m_appDir, category, copy.name).write(QStringLiteral("跳过"), m_clientStop.message);
        emit operationFinished(true, QStringLiteral("关闭客户端"), m_clientStop.message);
        return;
    }
    setBusy(true);
    launchUpdate(m_clientStop, clientRunning ? 1 : 0, clientRunning ? QStringLiteral("正在关闭客户端…")
        : QStringLiteral("当前版本没有可关闭的客户端，正在关闭远程登录器…"));
    launchUpdate(m_remote, remoteRunning ? 1 : 0, remoteRunning ? QStringLiteral("等待客户端关闭后关闭远程登录器…")
        : QStringLiteral("远程登录器未运行。"));
    const auto finishClient = [this, copy, category, clientRunning, remoteRunning](const OperationResult &clientResult) {
        OperationLogger(m_appDir, category, copy.name).write(
            clientResult.success ? QStringLiteral("成功") : QStringLiteral("失败"), clientResult.message);
        launchUpdate(m_clientStop, clientResult.success ? (clientRunning ? 2 : 0) : 3, clientRunning
            ? QStringLiteral("客户端关闭%1：%2").arg(clientResult.success ? QStringLiteral("成功") : QStringLiteral("失败"), clientResult.message)
            : QStringLiteral("当前版本没有可关闭的客户端。"));
        if (clientResult.success)
            launchUpdate(m_versionClient, 0, QStringLiteral("客户端已关闭"));
        if (!remoteRunning) {
            setBusy(false);
            emit operationFinished(clientResult.success, QStringLiteral("关闭客户端"), m_clientStop.message);
            return;
        }
        launchUpdate(m_remote, 1, QStringLiteral("正在关闭远程登录器…"));
        m_remoteLauncher.stop(copy.remoteLauncher, false, [this, copy, clientResult, clientRunning](const OperationResult &remoteResult) {
            OperationLogger(m_appDir, QStringLiteral("remote_launcher"), copy.name).write(
                remoteResult.success ? QStringLiteral("成功") : QStringLiteral("失败"), remoteResult.message);
            launchUpdate(m_remote, remoteResult.success ? 2 : 3,
                         QStringLiteral("远程登录器关闭%1：%2").arg(remoteResult.success ? QStringLiteral("成功") : QStringLiteral("失败"), remoteResult.message));
            if (!clientRunning)
                launchUpdate(m_clientStop, remoteResult.success ? 2 : 3, remoteResult.success
                    ? QStringLiteral("当前版本没有可关闭的客户端，已关闭远程登录器。") : m_remote.message);
            setBusy(false);
            emit operationFinished(clientResult.success && remoteResult.success, QStringLiteral("关闭客户端"),
                                   copy.name + QLatin1Char('\n') + m_clientStop.message + QLatin1Char('\n') + m_remote.message);
        });
    };
    if (clientRunning)
        m_remoteLauncher.stop(VersionClientLauncher::directory(copy), true, finishClient);
    else
        finishClient({true, QStringLiteral("当前版本没有可关闭的客户端。")});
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
    m_registry.refreshPathConfiguration(m_selected);
    refreshPathInspection();
    const auto *selected = requireVersion(QStringLiteral("path_replacement"), QStringLiteral("路径替换"));
    if (!selected)
        return;
    beginPathReplacement(*selected);
}

void GameController::beginPathReplacement(const VersionInfo &selected)
{
    const VersionInfo copy = selected;
    const QString appDir = m_appDir;
    m_pathReport = QStringLiteral("正在配置 %1 的服务端路径…\n服务端目录  %2\n%3")
        .arg(copy.name, QDir::toNativeSeparators(copy.serverDir), m_pathInspection.paths);
    m_pathReportHtml = m_pathReport.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
    m_pathResults.clear();
    m_pathOperation = {1, QStringLiteral("正在独立处理 %1 个配置文件，单个文件失败不会中断其他文件。")
        .arg(copy.pathReplacementFiles.size())};
    for (const QString &file : copy.pathReplacementFiles)
        m_pathResults.append(QVariantMap{{"file", file}, {"status", 1}, {"message", QStringLiteral("等待独立处理")}});
    emit pathReportChanged();
    setBusy(true, true);
    m_pathWatcher.setFuture(QtConcurrent::run([appDir, copy]() {
        return PathReplacement::run(appDir, copy);
    }));
}
