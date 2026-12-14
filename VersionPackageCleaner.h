#pragma once

#include "FileOperations.h"
#include <QStringList>
#include <functional>

class VersionPackageCleaner {
public:
    using Progress = std::function<void(const QString &, const QString &, int, qint64, qint64)>;
    explicit VersionPackageCleaner(const QString &appDir) : m_appDir(appDir) {}
    OperationResult clear(const QString &package, const Progress &progress = {}) const;
    static QStringList preservedFiles();
    static bool listRemovable(const QString &package, QStringList *entries, QString *error);
    static bool hasPendingCleanup(const QString &package);
    static int runHelper(const QStringList &arguments);

private:
    QString m_appDir;
};
