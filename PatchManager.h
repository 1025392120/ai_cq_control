#pragma once

#include "FileOperations.h"
#include "VersionRegistry.h"
#include <QMap>
#include <functional>

struct PatchStatus {
    QString id;
    QString name;
    QString error;
    bool pending = false;
};

class PatchManager {
public:
    using Progress = std::function<void(int, int, const QString &)>;

    PatchManager(const QString &appDir, const QString &clientDir);
    PatchStatus status() const;
    // Read the pristine files for snapshot generation while the caller holds patch.lock.
    bool originalFiles(QMap<QString, QString> *files, QStringList *addedDirs, QString *error) const;
    OperationResult install(const VersionInfo &version, const Progress &progress) const;
    OperationResult uninstall(const Progress &progress) const;
    OperationResult recover(const Progress &progress) const;

private:
    QString m_appDir;
    QString m_clientDir;
    QString m_dataDir;
};
