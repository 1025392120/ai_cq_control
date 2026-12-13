#pragma once

#include "FileOperations.h"
#include <functional>

class ProcessLauncher;

class ServerManager {
public:
    explicit ServerManager(ProcessLauncher &launcher);
    void run(const QString &exe, bool starting, std::function<void(const OperationResult &)> done);
    void openController(const QString &exe, std::function<void(const OperationResult &, qint64)> done);
    void startPrepared(const QString &exe, qint64 controllerPid,
                       std::function<void(const OperationResult &)> done);

private:
    void runOperation(const QString &exe, bool starting, bool openOnly, qint64 controllerPid,
                      std::function<void(const OperationResult &, qint64)> done);
    ProcessLauncher &m_launcher;
};
