#pragma once

#include "ClientLauncher.h"
#include "GameCenterConfigurator.h"
#include "LaunchToolsManager.h"
#include "PatchManager.h"
#include "PathReplacement.h"
#include "ProcessLauncher.h"
#include "RemoteLauncherManager.h"
#include "ServerManager.h"
#include "VersionRegistry.h"
#include "VersionDeletionManager.h"
#include "UsageGuideController.h"
#include "VersionSwitchCoordinator.h"

#include <QFutureWatcher>
#include <QObject>
#include <QProcess>

class GameController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList versions READ versions NOTIFY versionsChanged)
    Q_PROPERTY(int versionIndex READ versionIndex NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedVersion READ selectedVersion NOTIFY selectionChanged)
    Q_PROPERTY(QString gameCenterDir READ gameCenterDir NOTIFY selectionChanged)
    Q_PROPERTY(QString gameCenterExe READ gameCenterExe NOTIFY selectionChanged)
    Q_PROPERTY(QString patchDir READ patchDir NOTIFY selectionChanged)
    Q_PROPERTY(QString remoteLauncher READ remoteLauncher NOTIFY selectionChanged)
    Q_PROPERTY(QString clientExe READ clientExe NOTIFY selectionChanged)
    Q_PROPERTY(QString clientDir READ clientDir CONSTANT)
    Q_PROPERTY(QString versionMessage READ versionMessage NOTIFY versionsChanged)
    Q_PROPERTY(int extractionStatus READ extractionStatus NOTIFY extractionChanged)
    Q_PROPERTY(QString extractionMessage READ extractionMessage NOTIFY extractionChanged)
    Q_PROPERTY(QVariantList preparationSteps READ preparationSteps NOTIFY preparationProgressChanged)
    Q_PROPERTY(QString preparationFailure READ preparationFailure NOTIFY versionSelectionChanged)
    Q_PROPERTY(bool reextractOperation READ reextractOperation NOTIFY versionSelectionChanged)
    Q_PROPERTY(int versionSelectionStatus READ versionSelectionStatus NOTIFY versionSelectionChanged)
    Q_PROPERTY(QString versionSelectionMessage READ versionSelectionMessage NOTIFY versionSelectionChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool canReextractVersion READ canReextractVersion NOTIFY reextractAvailabilityChanged)
    Q_PROPERTY(bool canDeleteVersion READ canDeleteVersion NOTIFY deleteAvailabilityChanged)
    Q_PROPERTY(QObject *versionDeletion READ versionDeletion CONSTANT)
    Q_PROPERTY(QObject *gameCenterConfiguration READ gameCenterConfiguration CONSTANT)
    Q_PROPERTY(QObject *launchTools READ launchTools CONSTANT)
    Q_PROPERTY(QObject *usageGuide READ usageGuide CONSTANT)
    Q_PROPERTY(QObject *usageDemo READ usageDemo CONSTANT)
    Q_PROPERTY(bool autoConfigureGameCenter READ autoConfigureGameCenter WRITE setAutoConfigureGameCenter NOTIFY autoConfigureGameCenterChanged)
    Q_PROPERTY(QVariantList navigationPages READ navigationPages CONSTANT)
    Q_PROPERTY(QStringList visibleNavigationPages READ visibleNavigationPages NOTIFY visibleNavigationPagesChanged)
    Q_PROPERTY(bool fileOperation READ fileOperation NOTIFY busyChanged)
    Q_PROPERTY(bool patchRunning READ patchRunning NOTIFY busyChanged)
    Q_PROPERTY(int startStatus READ startStatus NOTIFY launchChanged)
    Q_PROPERTY(int stopStatus READ stopStatus NOTIFY launchChanged)
    Q_PROPERTY(int pServerStatus READ pServerStatus NOTIFY launchChanged)
    Q_PROPERTY(int clientStatus READ clientStatus NOTIFY launchChanged)
    Q_PROPERTY(QString startStatusMessage READ startStatusMessage NOTIFY launchChanged)
    Q_PROPERTY(QString stopStatusMessage READ stopStatusMessage NOTIFY launchChanged)
    Q_PROPERTY(QString pServerStatusMessage READ pServerStatusMessage NOTIFY launchChanged)
    Q_PROPERTY(QString clientStatusMessage READ clientStatusMessage NOTIFY launchChanged)
    Q_PROPERTY(QString versionClientDir READ versionClientDir NOTIFY selectionChanged)
    Q_PROPERTY(QString versionClientExe READ versionClientExe NOTIFY selectionChanged)
    Q_PROPERTY(int clientStopStatus READ clientStopStatus NOTIFY launchChanged)
    Q_PROPERTY(QString clientStopMessage READ clientStopMessage NOTIFY launchChanged)
    Q_PROPERTY(int versionClientStatus READ versionClientStatus NOTIFY launchChanged)
    Q_PROPERTY(QString versionClientMessage READ versionClientMessage NOTIFY launchChanged)
    Q_PROPERTY(QString patchStatus READ patchStatus NOTIFY patchChanged)
    Q_PROPERTY(bool pendingPatch READ pendingPatch NOTIFY patchChanged)
    Q_PROPERTY(QString patchResult READ patchResult NOTIFY patchChanged)
    Q_PROPERTY(int patchProgress READ patchProgress NOTIFY patchChanged)
    Q_PROPERTY(QStringList pathReplacementFiles READ pathReplacementFiles NOTIFY pathInspectionChanged)
    Q_PROPERTY(QString pathConfigurationMessage READ pathConfigurationMessage NOTIFY pathInspectionChanged)
    Q_PROPERTY(QString pathReport READ pathReport NOTIFY pathReportChanged)
    Q_PROPERTY(QString pathReportHtml READ pathReportHtml NOTIFY pathReportChanged)
    Q_PROPERTY(QVariantList pathResults READ pathResults NOTIFY pathReportChanged)
    Q_PROPERTY(int pathResultStatus READ pathResultStatus NOTIFY pathReportChanged)
    Q_PROPERTY(QString pathResultMessage READ pathResultMessage NOTIFY pathReportChanged)
    Q_PROPERTY(QString detectedPaths READ detectedPaths NOTIFY pathInspectionChanged)
    Q_PROPERTY(QString detectedPathsHtml READ detectedPathsHtml NOTIFY pathInspectionChanged)
    Q_PROPERTY(int pathStatus READ pathStatus NOTIFY pathInspectionChanged)
    Q_PROPERTY(QString pathStatusMessage READ pathStatusMessage NOTIFY pathInspectionChanged)
    Q_PROPERTY(int serverIdInstallStatus READ serverIdInstallStatus NOTIFY serverIdChanged)
    Q_PROPERTY(QString serverIdInstallMessage READ serverIdInstallMessage NOTIFY serverIdChanged)
    Q_PROPERTY(int serverIdStartStatus READ serverIdStartStatus NOTIFY serverIdChanged)
    Q_PROPERTY(QString serverIdStartMessage READ serverIdStartMessage NOTIFY serverIdChanged)
    Q_PROPERTY(int serverIdStateStatus READ serverIdStateStatus NOTIFY serverIdChanged)
    Q_PROPERTY(QString serverIdStateMessage READ serverIdStateMessage NOTIFY serverIdChanged)
    Q_PROPERTY(bool serverIdBusy READ serverIdBusy NOTIFY serverIdChanged)
    Q_PROPERTY(QString serverIdTranscript READ serverIdTranscript NOTIFY serverIdChanged)

public:
    explicit GameController(QObject *parent = nullptr);
    ~GameController() override;
    QVariantList versions() const { return m_choices; }
    int versionIndex() const;
    QString selectedVersion() const;
    QString gameCenterDir() const;
    QString gameCenterExe() const;
    QString patchDir() const;
    QString remoteLauncher() const;
    QString clientExe() const;
    QString clientDir() const;
    QString versionMessage() const { return m_versionMessage; }
    int extractionStatus() const { return m_extractionStatus; }
    QString extractionMessage() const { return m_extractionMessage; }
    QVariantList preparationSteps() const { return m_preparationSteps; }
    QString preparationFailure() const { return m_preparationFailure; }
    bool reextractOperation() const { return m_reextractOperation; }
    int versionSelectionStatus() const { return m_versionSelection.status; }
    QString versionSelectionMessage() const { return m_versionSelection.message; }
    bool busy() const { return m_busy || m_gameCenterConfiguration.busy() || m_launchTools.busy() || m_versionDeletion.busy(); }
    bool canDeleteVersion() const;
    QObject *versionDeletion() { return &m_versionDeletion; }
    bool canReextractVersion() const;
    QObject *gameCenterConfiguration() { return &m_gameCenterConfiguration; }
    QObject *launchTools() { return &m_launchTools; }
    QObject *usageGuide() { return &m_usageGuide; }
    QObject *usageDemo() { return &m_usageDemo; }
    bool autoConfigureGameCenter() const { return m_autoConfigureGameCenter; }
    void setAutoConfigureGameCenter(bool enabled);
    QVariantList navigationPages() const;
    QStringList visibleNavigationPages() const { return m_visibleNavigationPages; }
    bool fileOperation() const { return m_fileOperation || m_launchTools.busy(); }
    bool patchRunning() const { return m_patchRunning; }
    int startStatus() const { return m_serverStart.status; }
    int stopStatus() const { return m_serverStop.status; }
    int pServerStatus() const { return m_remote.status; }
    int clientStatus() const { return m_client.status; }
    QString startStatusMessage() const { return m_serverStart.message; }
    QString stopStatusMessage() const { return m_serverStop.message; }
    QString pServerStatusMessage() const { return m_remote.message; }
    QString clientStatusMessage() const { return m_client.message; }
    QString versionClientDir() const;
    QString versionClientExe() const;
    int clientStopStatus() const { return m_clientStop.status; }
    QString clientStopMessage() const { return m_clientStop.message; }
    int versionClientStatus() const { return m_versionClient.status; }
    QString versionClientMessage() const { return m_versionClient.message; }
    QString patchStatus() const;
    bool pendingPatch() const { return m_patchState.pending; }
    QString patchResult() const { return m_patchResult; }
    int patchProgress() const { return m_patchProgress; }
    QStringList pathReplacementFiles() const { return version() ? version()->pathReplacementFiles : VersionInfo::defaultPathFiles(); }
    QString pathConfigurationMessage() const { return version() ? version()->pathConfigurationMessage : QString(); }
    QString pathReport() const { return m_pathReport; }
    QString pathReportHtml() const { return m_pathReportHtml; }
    QVariantList pathResults() const { return m_pathResults; }
    int pathResultStatus() const { return m_pathOperation.status; }
    QString pathResultMessage() const { return m_pathOperation.message; }
    QString detectedPaths() const { return m_pathInspection.paths; }
    QString detectedPathsHtml() const { return m_pathInspection.htmlPaths; }
    int pathStatus() const { return m_pathInspection.status; }
    QString pathStatusMessage() const { return m_pathInspection.message; }
    int serverIdInstallStatus() const { return m_serverIdInstall.status; }
    QString serverIdInstallMessage() const { return m_serverIdInstall.message; }
    int serverIdStartStatus() const { return m_serverIdStart.status; }
    QString serverIdStartMessage() const { return m_serverIdStart.message; }
    int serverIdStateStatus() const { return m_serverIdState.status; }
    QString serverIdStateMessage() const { return m_serverIdState.message; }
    bool serverIdBusy() const { return m_serverIdBusy; }
    QString serverIdTranscript() const { return m_serverIdTranscript; }

    Q_INVOKABLE void reloadVersions();
    Q_INVOKABLE void setNavigationPageVisible(const QString &id, bool visible);
    Q_INVOKABLE void selectVersion(int index);
    Q_INVOKABLE void reextractVersion();
    Q_INVOKABLE void deleteVersion();
    Q_INVOKABLE void startGameCenter();
    Q_INVOKABLE void testGameCenterConfiguration();
    Q_INVOKABLE void stopGameCenter();
    Q_INVOKABLE void startPServer();
    Q_INVOKABLE void startClient();
    Q_INVOKABLE void toggleItemFilter();
    Q_INVOKABLE void toggleMonsterFilter();
    Q_INVOKABLE void stopClient();
    Q_INVOKABLE void startPatchedClient();
    Q_INVOKABLE void startVersionClient();
    Q_INVOKABLE void installPatch();
    Q_INVOKABLE void uninstallPatch();
    Q_INVOKABLE void recoverPatch();
    Q_INVOKABLE void refreshPatchStatus();
    Q_INVOKABLE void replacePaths();
    Q_INVOKABLE void registerServerId();

signals:
    void autoConfigureGameCenterChanged();
    void visibleNavigationPagesChanged();
    void versionsChanged();
    void extractionChanged();
    void preparationProgressChanged();
    void versionSelectionChanged();
    void selectionChanged();
    void busyChanged();
    void reextractAvailabilityChanged();
    void deleteAvailabilityChanged();
    void launchChanged();
    void patchChanged();
    void pathReportChanged();
    void pathInspectionChanged();
    void serverIdChanged();
    void operationFinished(bool success, const QString &title, const QString &message);
    void versionClientStarted(const QString &message);

private:
    struct State {
        int status = 0;
        QString message;
    };
    const VersionInfo *version() const;
    const VersionInfo *requireVersion(const QString &category, const QString &operation);
    void resetLaunchStatus();
    void initializeVersionDeletion();
    void loadNavigationSettings();
    void refreshPathInspection();
    void updatePathReport(const PathReplacementResult &result);
    void applyVersionSelection(const QString &id);
    void finishVersionSelection(bool success, const QString &message);
    VersionRegistry::Progress preparationProgressCallback();
    void updatePreparationProgress(const QString &phase, const QString &message, int status,
                                   qint64 completed = 0, qint64 total = 0);
    void beginPathReplacement(const VersionInfo &selected);
    void setBusy(bool busy, bool fileOperation = false);
    void runServer(bool start);
    QVector<VersionInfo> versionSnapshot() const;
    void beginServerVersionSwitch(const VersionInfo &target);
    void beginClientVersionSwitch(const VersionInfo &target);
    void launchSelectedClient(const VersionInfo &target);
    void runConfiguredServer(bool start);
    void beginConfiguredStartup(const QString &exe, const QString &name);
    void startGameCenterEngine(const QString &exe, const QString &name, qint64 controllerPid = 0);
    void finishGameCenterConfiguration(bool success, const QString &message);
    void launchUpdate(State &state, int status, const QString &message);
    void finishLaunch(State &state, const QString &category, const QString &action,
                      const QString &name, const OperationResult &result);
    void runPatch(const QString &action,
                  std::function<OperationResult(const PatchManager::Progress &)> job);
    void runServerIdStep(int step);
    void finishServerIdStep(int step, int exitCode, bool executed,
                            const QString &standardOutput, const QString &standardError, bool skipped = false);

    QString m_appDir;
    LaunchToolsManager m_launchTools;
    UsageGuideController m_usageGuide;
    UsageGuideSession m_usageDemo;
    VersionRegistry m_registry;
    VersionDeletionManager m_versionDeletion;
    ProcessLauncher m_process;
    ServerManager m_server;
    GameCenterConfigurator m_gameCenterConfiguration;
    RemoteLauncherManager m_remoteLauncher;
    ClientLauncher m_clientLauncher;
    VersionSwitchCoordinator m_versionSwitch;
    PatchManager m_patch;
    QFutureWatcher<OperationResult> m_patchWatcher;
    QFutureWatcher<PathReplacementResult> m_pathWatcher;
    QFutureWatcher<PathReplacementResult> m_serverPreparationWatcher;
    QFutureWatcher<OperationResult> m_versionClientWatcher;
    QFutureWatcher<OperationResult> m_extractionWatcher;
    QString m_extractingId;
    QVariantList m_choices;
    QString m_selected;
    QString m_versionMessage;
    int m_extractionStatus = 0;
    QString m_extractionMessage;
    QVariantList m_preparationSteps;
    QString m_preparationFailure;
    QString m_preparationPhase;
    bool m_reextractOperation = false;
    State m_versionSelection;
    bool m_selectingVersion = false;
    PatchStatus m_patchState;
    QString m_patchAction;
    QString m_patchResult;
    int m_patchProgress = 0;
    QString m_pathReport;
    QString m_pathReportHtml;
    QVariantList m_pathResults;
    State m_pathOperation;
    PathInspection m_pathInspection;
    State m_serverStart;
    State m_serverStop;
    State m_remote;
    State m_client;
    State m_versionClient;
    State m_clientStop;
    bool m_busy = false;
    bool m_autoConfigureGameCenter = true;
    QStringList m_visibleNavigationPages{QStringLiteral("game"), QStringLiteral("environment"), QStringLiteral("paths")};
    bool m_configureBeforeStartup = true;
    bool m_waitingForStartupConfiguration = false;
    QString m_preparedServerExe;
    QString m_preparedVersionName;
    qint64 m_preparedControllerPid = 0;
    bool m_fileOperation = false;
    bool m_patchRunning = false;
    State m_serverIdInstall;
    State m_serverIdStart;
    State m_serverIdState;
    ProcessLauncher m_serverIdLauncher;
    bool m_serverIdBusy = false;
    QString m_serverIdTranscript;
};
