#include "PatchScanner.h"
#include "FileOperations.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <algorithm>

bool PatchScanner::safeTarget(const QString &root, const QString &relative, QString *error)
{
    if (!FileOperations::isRelativePath(relative)) {
        *error = QStringLiteral("无效的补丁相对路径：%1").arg(relative);
        return false;
    }
    QString current = root;
    if (FileOperations::isLink(current)) {
        *error = QStringLiteral("补丁或客户端根目录使用了重解析点：%1").arg(current);
        return false;
    }
    const QStringList parts = relative.split(QLatin1Char('/'));
    for (int i = 0; i < parts.size(); ++i) {
        current = QDir(current).filePath(parts.at(i));
        const QFileInfo info(current);
        if (FileOperations::isLink(current) ||
            (info.exists() && i + 1 < parts.size() && !info.isDir())) {
            *error = QStringLiteral("补丁路径含重解析点或文件与目录冲突：%1").arg(current);
            return false;
        }
    }
    return true;
}

bool PatchScanner::scan(const QString &patchDir, const QString &clientDir, QVector<PatchSource> *files,
                         QStringList *createdDirs, QString *error)
{
    if (!QFileInfo(patchDir).isDir() || !QFileInfo(clientDir).isDir()) {
        *error = QStringLiteral("补丁目录或共享客户端目录不存在。\n%1\n%2").arg(patchDir, clientDir);
        return false;
    }
    if (!QFileInfo(patchDir).isReadable() || FileOperations::isLink(patchDir) ||
        FileOperations::isLink(clientDir)) {
        *error = QStringLiteral("补丁来源不可读，或补丁与客户端根目录使用了重解析点。\n%1\n%2")
                     .arg(patchDir, clientDir);
        return false;
    }
    const QDir patch(patchDir);
    const QDir client(clientDir);
    QSet<QString> entries;
    QHash<QString, QString> resolved;
    QHash<QString, QHash<QString, QString>> clientNames;
    const auto flags = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System;
    QDirIterator iterator(patchDir, flags, QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
        const QString source = iterator.next();
        const QFileInfo info = iterator.fileInfo();
        const QString relative = patch.relativeFilePath(source);
        const QString key = relative.toCaseFolded();
        if (!safeTarget(patchDir, relative, error))
            return false;
        if (entries.contains(key) || (!info.isFile() && !info.isDir()) || !info.isReadable()) {
            *error = QStringLiteral("补丁含重复路径、不可读文件或不可用目录：%1").arg(source);
            return false;
        }
        entries.insert(key);
        QString targetRelative;
        const QStringList parts = relative.split(QLatin1Char('/'));
        for (int i = 0; i < parts.size(); ++i) {
            const QString candidate = targetRelative.isEmpty() ? parts.at(i)
                : targetRelative + QLatin1Char('/') + parts.at(i);
            const QString folded = candidate.toCaseFolded();
            if (!resolved.contains(folded)) {
                if (!clientNames.contains(targetRelative)) {
                    QHash<QString, QString> names;
                    const QDir parent = targetRelative.isEmpty() ? client : QDir(client.filePath(targetRelative));
                    for (const QString &name : parent.entryList(flags))
                        names.insert(name.toCaseFolded(), name);
                    clientNames.insert(targetRelative, names);
                }
                const QString existingName = clientNames.value(targetRelative).value(parts.at(i).toCaseFolded());
                const QString parentPart = targetRelative.isEmpty() ? QString()
                    : targetRelative + QLatin1Char('/');
                resolved.insert(folded, parentPart + (existingName.isEmpty() ? parts.at(i) : existingName));
            }
            targetRelative = resolved.value(folded);
            if (info.isFile() && i + 1 < parts.size() && !QFileInfo::exists(client.filePath(targetRelative)) &&
                !createdDirs->contains(targetRelative))
                createdDirs->append(targetRelative);
        }
        if (!safeTarget(clientDir, targetRelative, error))
            return false;
        const QFileInfo target(client.filePath(targetRelative));
        if (target.exists() && target.isDir() != info.isDir()) {
            *error = QStringLiteral("补丁与客户端的文件和目录冲突：%1").arg(target.absoluteFilePath());
            return false;
        }
        if (info.isFile())
            files->append({source, targetRelative});
    }
    if (files->isEmpty()) {
        *error = QStringLiteral("补丁目录没有可安装的文件：%1").arg(patchDir);
        return false;
    }
    std::sort(files->begin(), files->end(), [](const PatchSource &a, const PatchSource &b) {
        return a.relative.toCaseFolded() < b.relative.toCaseFolded();
    });
    std::sort(createdDirs->begin(), createdDirs->end(), [](const QString &a, const QString &b) {
        return a.size() > b.size();
    });
    return true;
}
