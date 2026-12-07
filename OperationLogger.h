#pragma once

#include <QString>

class OperationLogger {
public:
    OperationLogger(const QString &appDir, const QString &category, const QString &version = {});
    QString path() const;
    void write(const QString &status, const QString &message) const;
    QString withPath(const QString &message) const;

private:
    QString m_path;
    QString m_version;
};
