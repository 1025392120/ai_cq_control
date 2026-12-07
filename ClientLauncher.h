#pragma once

#include "FileOperations.h"
#include "VersionRegistry.h"
#include <functional>

class ProcessLauncher;

class ClientLauncher {
public:
    explicit ClientLauncher(ProcessLauncher &launcher);
    void start(const QString &appDir, const QString &clientDir, const VersionInfo &version,
               std::function<void(const OperationResult &)> done);

private:
    ProcessLauncher &m_launcher;
};
