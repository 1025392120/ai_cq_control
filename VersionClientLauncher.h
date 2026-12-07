#pragma once

#include "FileOperations.h"
#include "VersionRegistry.h"

class VersionClientLauncher {
public:
    static QString directory(const VersionInfo &version);
    static OperationResult start(const QString &appDir, const QString &clientDir,
                                 const VersionInfo &version);
};
