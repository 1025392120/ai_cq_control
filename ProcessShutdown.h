#pragma once

#include "FileOperations.h"

class ProcessShutdown {
public:
    static OperationResult stop(const QString &target, bool directory);
};
