#pragma once

#include "FileOperations.h"
#include <functional>

class ProcessLauncher;

class ServerManager {
public:
    explicit ServerManager(ProcessLauncher &launcher);
    void run(const QString &exe, bool starting, std::function<void(const OperationResult &)> done);

private:
    ProcessLauncher &m_launcher;
};
