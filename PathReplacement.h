#pragma once

#include "FileOperations.h"
#include "VersionRegistry.h"

struct PathReplacementResult {
    OperationResult operation;
    QString report;
    QString htmlReport;
    QVariantList files;
};

struct PathInspection {
    QString paths;
    QString message;
    int status = 0; // 0 未选择，1 一致，2 需要替换，3 检查失败
    QString htmlPaths;
    QVariantList files;
};

class PathReplacement {
public:
    static const QStringList &targetFiles();
    static PathInspection inspect(const VersionInfo &version);
    static PathReplacementResult run(const QString &appDir, const VersionInfo &version);
};
