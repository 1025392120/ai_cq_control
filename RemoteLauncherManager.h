#pragma once

#include "FileOperations.h"
#include <functional>

class ProcessLauncher;

class RemoteLauncherManager {
public:
    explicit RemoteLauncherManager(ProcessLauncher &launcher);
    void start(const QString &exe, std::function<void(const OperationResult &)> done);
    void stop(const QString &target, bool directory, std::function<void(const OperationResult &)> done);

private:
    ProcessLauncher &m_launcher;
};
