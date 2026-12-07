#include "OperationLogger.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDebug>

OperationLogger::OperationLogger(const QString &appDir, const QString &category,
                                 const QString &version)
    : m_path(QDir(appDir).filePath(QStringLiteral("logs/") + category + QStringLiteral(".log"))),
      m_version(version)
{
}

QString OperationLogger::path() const
{
    return QDir::toNativeSeparators(m_path);
}

void OperationLogger::write(const QString &status, const QString &message) const
{
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QFile file(m_path);
    const QByteArray line = QStringLiteral("[%1] [%2] [%3] %4\n")
        .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs),
             m_version.isEmpty() ? QStringLiteral("未选版本") : m_version, status, message).toUtf8();
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append) || file.write(line) != line.size())
        qWarning().noquote() << path() << file.errorString();
}

QString OperationLogger::withPath(const QString &message) const
{
    return message + QStringLiteral("\n日志：") + path();
}
