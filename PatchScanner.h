#pragma once

#include <QStringList>
#include <QVector>

struct PatchSource {
    QString source;
    QString relative;
};

class PatchScanner {
public:
    static bool scan(const QString &patchDir, const QString &clientDir, QVector<PatchSource> *files,
                     QStringList *createdDirs, QString *error);
    static bool safeTarget(const QString &root, const QString &relative, QString *error);
};
