#pragma once

#include "ClientLauncher.h"
#include "PatchManager.h"
#include "PathReplacement.h"
#include "ProcessLauncher.h"
#include "RemoteLauncherManager.h"
#include "ServerManager.h"
#include "VersionRegistry.h"

#include <QFutureWatcher>
#include <QObject>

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
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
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
    Q_PROPERTY(QStringList pathReplacementFiles READ pathReplacementFiles CONSTANT)
    Q_PROPERTY(QString pathReport READ pathReport NOTIFY pathReportChanged)
    Q_PROPERTY(QString detectedPaths READ detectedPaths NOTIFY pathInspectionChanged)
    Q_PROPERTY(int pathStatus READ pathStatus NOTIFY pathInspectionChanged)
    Q_PROPERTY(QString pathStatusMessage READ pathStatusMessage NOTIFY pathInspectionChanged)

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
    bool busy() const { return m_busy; }
    bool fileOperation() const { return m_fileOperation; }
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
    QStringList pathReplacementFiles() const { return PathReplacement::targetFiles(); }
    QString pathReport() const { return m_pathReport; }
    QString detectedPaths() const { return m_pathInspection.paths; }
    int pathStatus() const { return m_pathInspection.status; }
    QString pathStatusMessage() const { return m_pathInspection.message; }

    Q_INVOKABLE void reloadVersions();
    Q_INVOKABLE void selectVersion(int index);
    Q_INVOKABLE void startGameCenter();
    Q_INVOKABLE void stopGameCenter();
    Q_INVOKABLE void startPServer();
    Q_INVOKABLE void startClient();
    Q_INVOKABLE void stopClient();
    Q_INVOKABLE void startPatchedClient();
    Q_INVOKABLE void startVersionClient();
    Q_INVOKABLE void installPatch();
    Q_INVOKABLE void uninstallPatch();
    Q_INVOKABLE void recoverPatch();
    Q_INVOKABLE void refreshPatchStatus();
    Q_INVOKABLE void replacePaths();

signals:
    void versionsChanged();
    void extractionChanged();
    void selectionChanged();
    void busyChanged();
    void launchChanged();
    void patchChanged();
    void pathReportChanged();
    void pathInspectionChanged();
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
    void refreshPathInspection();
    void setBusy(bool busy, bool fileOperation = false);
    void runServer(bool start);
    void runConfiguredServer(bool start);
    void launchUpdate(State &state, int status, const QString &message);
    void finishLaunch(State &state, const QString &category, const QString &action,
                      const QString &name, const OperationResult &result);
    void runPatch(const QString &action,
                  std::function<OperationResult(const PatchManager::Progress &)> job);

    QString m_appDir;
    VersionRegistry m_registry;
    ProcessLauncher m_process;
    ServerManager m_server;
    RemoteLauncherManager m_remoteLauncher;
    ClientLauncher m_clientLauncher;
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
    PatchStatus m_patchState;
    QString m_patchAction;
    QString m_patchResult;
    int m_patchProgress = 0;
    QString m_pathReport;
    PathInspection m_pathInspection;
    State m_serverStart;
    State m_serverStop;
    State m_remote;
    State m_client;
    State m_versionClient;
    State m_clientStop;
    bool m_busy = false;
    bool m_fileOperation = false;
    bool m_patchRunning = false;
};
