#pragma once

#include "FileOperations.h"

#include <QObject>
#include <QProcess>
#include <functional>

class ProcessLauncher : public QObject {
public:
    struct Result {
        int exitCode = -1;
        bool normalExit = false;
        bool timedOut = false;
        QString error;
        QByteArray output;
        QByteArray diagnostics;
    };
    using Completion = std::function<void(const Result &)>;

    explicit ProcessLauncher(QObject *parent = nullptr);
    void runPowerShell(const QStringList &arguments, const QString &workingDir, int timeoutMs,
                       Completion done, const QByteArray &input = {});
    void runCommand(const QString &command, const QString &workingDir, int timeoutMs,
                    Completion done, const QString &target);
    static OperationResult launchResult(const Result &result, const QString &exe, const QString &name);
    static QString runningClient(const QString &clientDir, const QStringList &knownExecutables,
                                 QString *error, qint64 *processId = nullptr);
    static QString runningExecutable(const QString &exe, QString *error);
    static QString runningExecutable(const QString &directory, const QStringList &executables, QString *error);
};
