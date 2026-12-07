#pragma once

#include <QByteArray>
#include <QString>

struct OperationResult {
    bool success = false;
    QString message;
};

namespace FileOperations {
bool isRelativePath(const QString &path);
bool read(const QString &path, QByteArray *data, QString *error);
bool write(const QString &path, const QByteArray &data, QString *error);
QByteArray sha256(const QString &path, QString *error);
bool copyVerified(const QString &source, const QString &target, const QByteArray &expected,
                  QString *error);
bool moveReplace(const QString &source, const QString &target, QString *error);
bool canChange(const QString &path, QString *error);
bool isLink(const QString &path);
}
