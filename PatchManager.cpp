#include "PatchManager.h"
#include "OperationLogger.h"
#include "PatchScanner.h"
#include "ProcessLauncher.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSet>
#include <QStorageInfo>
#include <QUuid>

namespace {
struct Record {
    QString relative;
    QByteArray original;
    QByteArray installed;
    QByteArray beforeRemoval;
};

struct Manifest {
    QString id;
    QString version;
    QString name;
    QString clientExe;
    QString clientDir;
    QString sourceDir;
    QString installedAt;
    QVector<Record> files;
    QStringList dirs;
};

struct Journal {
    QString id;
    Manifest manifest;
    bool uninstalling = false;
    int touched = 0;
};

struct Paths {
    QDir data;
    QDir client;
    QString state() const { return data.filePath(QStringLiteral("State/patch_state.json")); }
    QString journal() const { return data.filePath(QStringLiteral("Journal/active.json")); }
    QString backup(const Manifest &manifest) const {
        return data.filePath(QStringLiteral("Backup/") + manifest.id);
    }
    QString work(const Journal &journal) const {
        return data.filePath(QStringLiteral("Work/") + journal.id);
    }
    QString recovery(const Journal &journal) const {
        return data.filePath(QStringLiteral("Recovery/") + journal.id);
    }
    QString snapshot(const Journal &journal, const Record &record) const {
        const QString directory = record.beforeRemoval == record.installed
            ? work(journal) : recovery(journal);
        return QDir(directory).filePath(record.relative);
    }
};

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool validId(const QString &id)
{
    return !QUuid(id).isNull() && QUuid(id).toString(QUuid::WithoutBraces) == id;
}

QString hex(const QByteArray &hash)
{
    return QString::fromLatin1(hash.toHex());
}

bool decodeHash(const QJsonValue &value, QByteArray *hash, bool optional)
{
    if (!value.isString())
        return false;
    const QString text = value.toString();
    if (optional && text.isEmpty())
        return true;
    static const QRegularExpression syntax(QStringLiteral("^[0-9a-f]{64}$"));
    if (!syntax.match(text).hasMatch())
        return false;
    *hash = QByteArray::fromHex(text.toLatin1());
    return true;
}

QJsonObject encode(const Manifest &manifest)
{
    QJsonArray files;
    for (const Record &record : manifest.files)
        files.append(QJsonObject{{QStringLiteral("relativePath"), record.relative},
                                {QStringLiteral("originalExists"), !record.original.isEmpty()},
                                {QStringLiteral("originalHash"), hex(record.original)},
                                {QStringLiteral("installedHash"), hex(record.installed)},
                                {QStringLiteral("beforeRemovalHash"), hex(record.beforeRemoval)}});
    return {{QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("installed"), true},
            {QStringLiteral("transactionId"), manifest.id},
            {QStringLiteral("versionId"), manifest.version},
            {QStringLiteral("versionName"), manifest.name},
            {QStringLiteral("clientExe"), manifest.clientExe},
            {QStringLiteral("clientDirectory"), manifest.clientDir},
            {QStringLiteral("sourceDirectory"), manifest.sourceDir},
            {QStringLiteral("installTime"), manifest.installedAt},
            {QStringLiteral("createdDirs"), QJsonArray::fromStringList(manifest.dirs)},
            {QStringLiteral("files"), files}};
}

bool decode(const QJsonObject &data, const Paths &paths, Manifest *manifest)
{
    manifest->id = data.value(QStringLiteral("transactionId")).toString();
    manifest->version = data.value(QStringLiteral("versionId")).toString();
    manifest->name = data.value(QStringLiteral("versionName")).toString();
    manifest->clientExe = data.value(QStringLiteral("clientExe")).toString();
    manifest->clientDir = data.value(QStringLiteral("clientDirectory")).toString();
    manifest->sourceDir = data.value(QStringLiteral("sourceDirectory")).toString();
    manifest->installedAt = data.value(QStringLiteral("installTime")).toString();
    if (data.value(QStringLiteral("schemaVersion")).toInt() != 1 ||
        !data.value(QStringLiteral("installed")).toBool() || !validId(manifest->id) ||
        manifest->name.isEmpty() || manifest->version.isEmpty() ||
        manifest->clientDir != paths.client.absolutePath() ||
        !FileOperations::isRelativePath(manifest->clientExe) ||
        !data.value(QStringLiteral("createdDirs")).isArray())
        return false;
    QSet<QString> files;
    QSet<QString> fileParents;
    for (const QJsonValue &value : data.value(QStringLiteral("files")).toArray()) {
        const QJsonObject item = value.toObject();
        Record record;
        record.relative = item.value(QStringLiteral("relativePath")).toString();
        const QString key = record.relative.toCaseFolded();
        if (!FileOperations::isRelativePath(record.relative) || files.contains(key) ||
            !decodeHash(item.value(QStringLiteral("originalHash")), &record.original, true) ||
            !decodeHash(item.value(QStringLiteral("installedHash")), &record.installed, false) ||
            !decodeHash(item.value(QStringLiteral("beforeRemovalHash")), &record.beforeRemoval, true) ||
            item.value(QStringLiteral("originalExists")).toBool() != !record.original.isEmpty())
            return false;
        files.insert(key);
        manifest->files.append(record);
        int slash = key.lastIndexOf(QLatin1Char('/'));
        while (slash >= 0) {
            fileParents.insert(key.left(slash));
            slash = slash > 0 ? key.lastIndexOf(QLatin1Char('/'), slash - 1) : -1;
        }
    }
    QSet<QString> directories;
    for (const QJsonValue &value : data.value(QStringLiteral("createdDirs")).toArray()) {
        const QString dir = value.toString();
        const QString key = dir.toCaseFolded();
        if (!FileOperations::isRelativePath(dir) || !fileParents.contains(key) || directories.contains(key))
            return false;
        directories.insert(key);
        manifest->dirs.append(dir);
    }
    return (files & fileParents).isEmpty() && files.contains(manifest->clientExe.toCaseFolded());
}

QJsonObject readJson(const QString &path, QString *error)
{
    QByteArray bytes;
    if (!FileOperations::read(path, &bytes, error))
        return {};
    const QJsonObject result = QJsonDocument::fromJson(bytes).object();
    if (result.isEmpty())
        *error = QStringLiteral("补丁记录无法解析：%1").arg(path);
    return result;
}

bool readState(const Paths &paths, Manifest *manifest, QString *error)
{
    if (!QFileInfo::exists(paths.state()))
        return true;
    const QJsonObject data = readJson(paths.state(), error);
    if (data.isEmpty())
        return false;
    if (decode(data, paths, manifest))
        return true;
    *error = QStringLiteral("补丁安装记录无效：%1").arg(paths.state());
    return false;
}

bool readJournal(const Paths &paths, Journal *journal, QString *error)
{
    const QJsonObject data = readJson(paths.journal(), error);
    if (data.isEmpty())
        return false;
    journal->id = data.value(QStringLiteral("id")).toString();
    journal->touched = data.value(QStringLiteral("touched")).toInt(-1);
    const QString operation = data.value(QStringLiteral("operation")).toString();
    journal->uninstalling = operation == QStringLiteral("uninstall");
    if (validId(journal->id) && decode(data.value(QStringLiteral("manifest")).toObject(), paths,
                                     &journal->manifest) &&
        journal->touched >= 0 && journal->touched <= journal->manifest.files.size() &&
        (journal->uninstalling ? journal->id != journal->manifest.id
                               : operation == QStringLiteral("install") && journal->id == journal->manifest.id))
        return true;
    *error = QStringLiteral("补丁事务记录无效：%1").arg(paths.journal());
    return false;
}

bool saveJournal(const Paths &paths, const Journal &journal, QString *error)
{
    const QJsonObject data{{QStringLiteral("id"), journal.id}, {QStringLiteral("touched"), journal.touched},
                           {QStringLiteral("operation"), journal.uninstalling
                                ? QStringLiteral("uninstall") : QStringLiteral("install")},
                           {QStringLiteral("manifest"), encode(journal.manifest)}};
    return FileOperations::write(paths.journal(), QJsonDocument(data).toJson(QJsonDocument::Compact), error);
}

bool dataAvailable(const Paths &paths, QString *error)
{
    for (const QString &relative : {QStringLiteral("Backup/.check"), QStringLiteral("Work/.check"),
                                    QStringLiteral("Recovery/.check"), QStringLiteral("State/patch_state.json"),
                                    QStringLiteral("Journal/active.json"), QStringLiteral("patch.lock")}) {
        if (!PatchScanner::safeTarget(paths.data.absolutePath(), relative, error))
            return false;
    }
    if (QDir().mkpath(paths.data.absolutePath()))
        return true;
    *error = QStringLiteral("无法创建补丁数据目录：%1").arg(paths.data.absolutePath());
    return false;
}

bool clientIdle(const Paths &paths, const QString &exe, QString *error)
{
    if (!QFileInfo(paths.client.absolutePath()).isDir()) {
        *error = QStringLiteral("找不到共享客户端目录：%1").arg(paths.client.absolutePath());
        return false;
    }
    const QString running = ProcessLauncher::runningClient(paths.client.absolutePath(),
                                                           {QFileInfo(exe).fileName()}, error);
    if (!running.isEmpty())
        *error = QStringLiteral("客户端正在运行，请先关闭：%1").arg(QDir::toNativeSeparators(running));
    return error->isEmpty();
}

bool availableSpace(const Paths &paths, qint64 bytes, QString *error)
{
    const QStorageInfo clientDisk(paths.client.absolutePath());
    const QStorageInfo dataDisk(paths.data.absolutePath());
    if (!clientDisk.isValid() || !clientDisk.isReady() || !dataDisk.isValid() ||
        clientDisk.rootPath() != dataDisk.rootPath()) {
        *error = QStringLiteral("客户端和补丁暂存目录需要位于同一可用磁盘。");
        return false;
    }
    constexpr qint64 reserve = 4 * 1024 * 1024;
    if (dataDisk.bytesAvailable() >= bytes + reserve)
        return true;
    *error = QStringLiteral("磁盘空间不足。需要约 %1 MiB，可用 %2 MiB。")
                 .arg((bytes + reserve) / (1024 * 1024)).arg(dataDisk.bytesAvailable() / (1024 * 1024));
    return false;
}

bool currentHash(const QString &path, QByteArray *hash, QString *error)
{
    hash->clear();
    if (!QFileInfo::exists(path))
        return true;
    if (QFileInfo(path).isFile()) {
        *hash = FileOperations::sha256(path, error);
        return !hash->isEmpty();
    }
    *error = QStringLiteral("目标不是普通文件：%1").arg(path);
    return false;
}

bool expect(const QString &path, const QByteArray &expected, QString *error)
{
    QByteArray actual;
    if (!currentHash(path, &actual, error))
        return false;
    if (actual == expected)
        return true;
    *error = QStringLiteral("文件状态或 SHA-256 校验不一致：%1\n预期 %2，实际 %3")
                 .arg(path, expected.isEmpty() ? QStringLiteral("不存在") : hex(expected),
                      actual.isEmpty() ? QStringLiteral("不存在") : hex(actual));
    return false;
}

bool removeFile(const QString &path, QString *error)
{
    if (!QFileInfo::exists(path) || QFile::remove(path))
        return true;
    *error = QStringLiteral("无法删除事务中的文件：%1").arg(path);
    return false;
}

void pruneDirs(const Paths &paths, const Manifest &manifest)
{
    for (const QString &dir : manifest.dirs) {
        QString error;
        if (PatchScanner::safeTarget(paths.client.absolutePath(), dir, &error))
            paths.client.rmdir(dir);
    }
}

bool removeScratch(const QString &dir)
{
    if (FileOperations::isLink(dir))
        return false;
    QDir scratch(dir);
    if (!scratch.exists())
        return true;
    const auto filters = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;
    bool cleared = true;
    for (const QFileInfo &item : scratch.entryInfoList(filters)) {
        const QString path = item.absoluteFilePath();
        if (FileOperations::isLink(path) ||
            (item.isDir() ? !removeScratch(path) : !QFile::remove(path)))
            cleared = false;
    }
    return cleared && QDir().rmdir(dir);
}

void cleanScratch(const QString &dir, const OperationLogger &log)
{
    if (!removeScratch(dir))
        log.write(QStringLiteral("清理失败"), dir);
}

bool undoFiles(const Paths &paths, const Journal &journal, const PatchManager::Progress &progress,
               const OperationLogger &log, QString *error)
{
    QStringList failures;
    for (int i = journal.touched - 1; i >= 0; --i) {
        const Record &record = journal.manifest.files.at(i);
        const QString target = paths.client.filePath(record.relative);
        const QString backup = QDir(paths.backup(journal.manifest)).filePath(record.relative);
        progress(journal.touched - 1 - i, journal.touched, QStringLiteral("回滚 %1").arg(record.relative));
        QString reason;
        QByteArray current;
        if (!PatchScanner::safeTarget(paths.client.absolutePath(), record.relative, &reason) ||
            !currentHash(target, &current, &reason)) {
            failures << reason;
            continue;
        }
        if (!journal.uninstalling) {
            if (current == record.original)
                continue;
            if (current != record.installed) {
                failures << QStringLiteral("客户端文件已被外部改变，保留当前文件和备份：%1").arg(target);
                continue;
            }
            const bool restored = record.original.isEmpty() ? removeFile(target, &reason)
                : FileOperations::copyVerified(backup, target, record.original, &reason);
            if (!restored || !expect(target, record.original, &reason)) {
                failures << reason;
                continue;
            }
        } else {
            const QString snapshot = paths.snapshot(journal, record);
            if (record.beforeRemoval.isEmpty()) {
                if (current.isEmpty())
                    continue;
                if (current != record.original || !removeFile(target, &reason)) {
                    failures << (reason.isEmpty() ? QStringLiteral("客户端文件已被外部改变：%1").arg(target) : reason);
                    continue;
                }
            } else if (QFileInfo::exists(snapshot)) {
                if (!current.isEmpty() && current != record.original) {
                    failures << QStringLiteral("客户端文件已被外部改变，保留当前文件和恢复数据：%1").arg(target);
                    continue;
                }
                if (!expect(snapshot, record.beforeRemoval, &reason) ||
                    !FileOperations::moveReplace(snapshot, target, &reason) ||
                    !expect(target, record.beforeRemoval, &reason)) {
                    failures << reason;
                    continue;
                }
            } else if (current != record.beforeRemoval) {
                failures << QStringLiteral("找不到卸载前的文件快照：%1").arg(snapshot);
                continue;
            }
        }
        log.write(QStringLiteral("回滚已验证"), target);
    }
    if (!journal.uninstalling)
        pruneDirs(paths, journal.manifest);
    *error = failures.join(QLatin1Char('\n'));
    return failures.isEmpty();
}

bool resolveJournal(const Paths &paths, const PatchManager::Progress &progress,
                    const OperationLogger &log, QString *error)
{
    if (!QFileInfo::exists(paths.journal()))
        return true;
    Journal journal;
    Manifest state;
    if (!readJournal(paths, &journal, error) || !readState(paths, &state, error))
        return false;
    if (!state.id.isEmpty() && state.id != journal.manifest.id) {
        *error = QStringLiteral("活动补丁与待恢复的事务不一致：%1").arg(paths.journal());
        return false;
    }
    const bool committed = journal.uninstalling ? state.id.isEmpty() : state.id == journal.manifest.id;
    if (!committed && journal.touched > 0 &&
        (!clientIdle(paths, journal.manifest.clientExe, error) || !undoFiles(paths, journal, progress, log, error)))
        return false;
    if (!removeFile(paths.journal(), error))
        return false;
    cleanScratch(paths.work(journal), log);
    if (committed == journal.uninstalling)
        cleanScratch(paths.backup(journal.manifest), log);
    if (committed && journal.uninstalling)
        pruneDirs(paths, journal.manifest);
    log.write(QStringLiteral("恢复完成"), journal.id);
    return true;
}

OperationResult result(const OperationLogger &log, bool success, const QString &message)
{
    log.write(success ? QStringLiteral("成功") : QStringLiteral("失败"), message);
    return {success, log.withPath(message)};
}

OperationResult interrupted(const Paths &paths, const PatchManager::Progress &progress,
                            const OperationLogger &log, const QString &reason)
{
    QString recoveryError;
    const bool recovered = resolveJournal(paths, progress, log, &recoveryError);
    return result(log, false, reason + QLatin1Char('\n') + (recovered
        ? QStringLiteral("操作已回滚，客户端保持操作前状态。")
        : QStringLiteral("自动回滚未完成，恢复记录已保留：%1\n%2")
              .arg(paths.journal(), recoveryError)));
}

}

PatchManager::PatchManager(const QString &appDir, const QString &clientDir)
    : m_appDir(appDir), m_clientDir(clientDir),
      m_dataDir(QDir(QFileInfo(clientDir).absolutePath()).filePath(QStringLiteral("PatchData")))
{
}

PatchStatus PatchManager::status() const
{
    const Paths paths{QDir(m_dataDir), QDir(m_clientDir)};
    Manifest manifest;
    PatchStatus status;
    const bool pending = QFileInfo::exists(paths.journal());
    if (readState(paths, &manifest, &status.error)) {
        status.id = manifest.version;
        status.name = manifest.name;
    }
    status.pending = pending;
    return status;
}

bool PatchManager::originalFiles(QMap<QString, QString> *files, QStringList *addedDirs, QString *error) const
{
    const Paths paths{QDir(m_dataDir), QDir(m_clientDir)};
    if (!dataAvailable(paths, error))
        return false;
    if (QFileInfo::exists(paths.journal())) {
        *error = QStringLiteral("存在未完成的补丁事务，请在客户端补丁页面恢复后重试。");
        return false;
    }
    Manifest manifest;
    if (!readState(paths, &manifest, error))
        return false;
    *addedDirs = manifest.dirs;
    for (const Record &record : manifest.files) {
        QString source;
        if (!record.original.isEmpty()) {
            const QString relative = QStringLiteral("Backup/") + manifest.id + QLatin1Char('/') + record.relative;
            if (!PatchScanner::safeTarget(paths.data.absolutePath(), relative, error))
                return false;
            source = paths.data.filePath(relative);
            if (!QFileInfo(source).isFile()) {
                *error = QStringLiteral("缺少原始客户端备份：%1").arg(QDir::toNativeSeparators(source));
                return false;
            }
            if (!expect(source, record.original, error))
                return false;
        }
        files->insert(record.relative, source);
    }
    return true;
}

OperationResult PatchManager::install(const VersionInfo &version, const Progress &progress) const
{
    const OperationLogger log(m_appDir, QStringLiteral("patch"), version.name);
    const Paths paths{QDir(m_dataDir), QDir(m_clientDir)};
    log.write(QStringLiteral("开始安装"), version.patchDir + QStringLiteral(" → ") + m_clientDir);
    QString error;
    if (!dataAvailable(paths, &error))
        return result(log, false, error);
    QLockFile lock(paths.data.filePath(QStringLiteral("patch.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0))
        return result(log, false, QStringLiteral("共享客户端正在被其他 AutoPy 实例操作，或补丁目录不可写。"));
    Manifest state;
    if (!resolveJournal(paths, progress, log, &error) || !readState(paths, &state, &error))
        return result(log, false, error);
    if (!state.id.isEmpty())
        return result(log, false, QStringLiteral("当前已安装 %1，请先卸载当前补丁。").arg(state.name));
    if (!clientIdle(paths, version.clientExe, &error))
        return result(log, false, error);

    Journal journal;
    journal.id = newId();
    Manifest &manifest = journal.manifest;
    manifest.id = journal.id;
    manifest.version = version.id;
    manifest.name = version.name;
    manifest.clientExe = version.clientExe;
    manifest.clientDir = m_clientDir;
    manifest.sourceDir = version.patchDir;
    manifest.installedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QVector<PatchSource> sources;
    if (!PatchScanner::scan(version.patchDir, m_clientDir, &sources, &manifest.dirs, &error))
        return result(log, false, error);
    if (!QFileInfo(QDir(version.patchDir).filePath(version.clientExe)).isFile())
        return result(log, false, QStringLiteral("补丁中缺少客户端启动程序：%1").arg(version.clientExe));
    qint64 required = 0;
    for (const PatchSource &source : sources) {
        const QFileInfo target(paths.client.filePath(source.relative));
        if (target.exists() && !FileOperations::canChange(target.absoluteFilePath(), &error))
            return result(log, false, QStringLiteral("无法替换客户端文件。\n") + error);
        required += QFileInfo(source.source).size() + target.size();
    }
    if (!availableSpace(paths, required, &error))
        return result(log, false, error);

    const int total = sources.size();
    for (int i = 0; i < total; ++i) {
        const PatchSource &source = sources.at(i);
        progress(i, 3 * total, QStringLiteral("分析 %1").arg(source.relative));
        Record entry;
        entry.relative = source.relative;
        entry.installed = FileOperations::sha256(source.source, &error);
        if (entry.installed.isEmpty() ||
            !currentHash(paths.client.filePath(source.relative), &entry.original, &error))
            return result(log, false, error);
        manifest.files.append(entry);
    }
    if (!saveJournal(paths, journal, &error))
        return result(log, false, error);
    const QDir backup(paths.backup(manifest));
    const QDir stage(paths.work(journal));
    for (int i = 0; i < total; ++i) {
        const Record &record = manifest.files.at(i);
        const QString target = paths.client.filePath(record.relative);
        progress(total + i, 3 * total, QStringLiteral("备份和暂存 %1").arg(record.relative));
        if ((!record.original.isEmpty() &&
             !FileOperations::copyVerified(target, backup.filePath(record.relative), record.original, &error)) ||
            !FileOperations::copyVerified(sources.at(i).source, stage.filePath(record.relative),
                                          record.installed, &error))
            return interrupted(paths, progress, log, error);
        log.write(QStringLiteral("备份和暂存已验证"), QStringLiteral("%1\n原始 SHA-256 %2\n补丁 SHA-256 %3")
            .arg(target, record.original.isEmpty() ? QStringLiteral("原文件不存在") : hex(record.original),
                 hex(record.installed)));
    }
    if (!clientIdle(paths, version.clientExe, &error))
        return interrupted(paths, progress, log, error);
    for (int i = 0; i < total; ++i) {
        const Record &record = manifest.files.at(i);
        const QString target = paths.client.filePath(record.relative);
        progress(2 * total + i, 3 * total, QStringLiteral("安装并验证 %1").arg(record.relative));
        if (!PatchScanner::safeTarget(m_clientDir, record.relative, &error) ||
            !expect(target, record.original, &error))
            return interrupted(paths, progress, log, error);
        journal.touched = i + 1;
        if (!saveJournal(paths, journal, &error) ||
            !FileOperations::moveReplace(stage.filePath(record.relative), target, &error) ||
            !expect(target, record.installed, &error))
            return interrupted(paths, progress, log, error);
        log.write(QStringLiteral("安装已验证"), target + QStringLiteral(" SHA-256 ") + hex(record.installed));
    }
    if (!FileOperations::write(paths.state(), QJsonDocument(encode(manifest)).toJson(), &error))
        return interrupted(paths, progress, log, error);
    const bool cleaned = resolveJournal(paths, progress, log, &error);
    progress(3 * total, 3 * total, QStringLiteral("安装完成"));
    QString message = QStringLiteral("%1补丁已安装并验证（%2 个文件）。").arg(manifest.name).arg(total);
    if (!cleaned)
        message += QStringLiteral("\n安装已提交，事务清理待重试：%1").arg(error);
    return result(log, true, message);
}

OperationResult PatchManager::uninstall(const Progress &progress) const
{
    const Paths paths{QDir(m_dataDir), QDir(m_clientDir)};
    const OperationLogger initial(m_appDir, QStringLiteral("patch"));
    initial.write(QStringLiteral("开始卸载"), m_clientDir);
    QString error;
    if (!dataAvailable(paths, &error))
        return result(initial, false, error);
    QLockFile lock(paths.data.filePath(QStringLiteral("patch.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0))
        return result(initial, false, QStringLiteral("共享客户端正在被其他 AutoPy 实例操作，或补丁目录不可写。"));
    Journal journal;
    journal.id = newId();
    journal.uninstalling = true;
    Manifest &manifest = journal.manifest;
    if (!resolveJournal(paths, progress, initial, &error) || !readState(paths, &manifest, &error))
        return result(initial, false, error);
    if (manifest.id.isEmpty())
        return result(initial, false, QStringLiteral("???????????"));
    const OperationLogger log(m_appDir, QStringLiteral("patch"), manifest.name);
    log.write(QStringLiteral("预检卸载"), m_clientDir + QStringLiteral("\n安装事务：") + manifest.id);
    if (!clientIdle(paths, manifest.clientExe, &error))
        return result(log, false, error);
    const QDir backup(paths.backup(manifest));
    const int total = manifest.files.size();
    qint64 required = 0;
    for (int i = 0; i < total; ++i) {
        Record &record = manifest.files[i];
        const QString target = paths.client.filePath(record.relative);
        progress(i, 2 * total, QStringLiteral("检查备份 %1").arg(record.relative));
        if (!PatchScanner::safeTarget(m_clientDir, record.relative, &error) ||
            !PatchScanner::safeTarget(backup.absolutePath(), record.relative, &error) ||
            !currentHash(target, &record.beforeRemoval, &error) ||
            (!record.beforeRemoval.isEmpty() && !FileOperations::canChange(target, &error)))
            return result(log, false, error);
        if (!record.original.isEmpty()) {
            const QString original = backup.filePath(record.relative);
            if (!expect(original, record.original, &error))
                return result(log, false, QStringLiteral("无法使用原始文件备份。\n") + error);
            required += QFileInfo(original).size();
        }
    }
    if (!availableSpace(paths, required, &error) || !clientIdle(paths, manifest.clientExe, &error) ||
        !saveJournal(paths, journal, &error))
        return result(log, false, error);

    int preserved = 0;
    for (int i = 0; i < total; ++i) {
        const Record &record = manifest.files.at(i);
        const QString target = paths.client.filePath(record.relative);
        progress(total + i, 2 * total, QStringLiteral("恢复并验证 %1").arg(record.relative));
        if (!PatchScanner::safeTarget(m_clientDir, record.relative, &error) ||
            !expect(target, record.beforeRemoval, &error))
            return interrupted(paths, progress, log, error);
        journal.touched = i + 1;
        if (!saveJournal(paths, journal, &error))
            return interrupted(paths, progress, log, error);
        if (!record.beforeRemoval.isEmpty()) {
            const QString snapshot = paths.snapshot(journal, record);
            if (!FileOperations::moveReplace(target, snapshot, &error) ||
                !expect(snapshot, record.beforeRemoval, &error))
                return interrupted(paths, progress, log, error);
            if (record.beforeRemoval != record.installed) {
                ++preserved;
                log.write(QStringLiteral("保留安装后修改"), snapshot);
            }
        }
        if ((!record.original.isEmpty() && !FileOperations::copyVerified(backup.filePath(record.relative),
                    target, record.original, &error)) || !expect(target, record.original, &error))
            return interrupted(paths, progress, log, error);
        log.write(QStringLiteral("卸载已验证"), target + (record.original.isEmpty()
            ? QStringLiteral("（补丁新增文件已清理）") : QStringLiteral(" SHA-256 ") + hex(record.original)));
    }
    if (!removeFile(paths.state(), &error))
        return interrupted(paths, progress, log, error);
    const bool cleaned = resolveJournal(paths, progress, log, &error);
    progress(2 * total, 2 * total, QStringLiteral("卸载完成"));
    QString message = QStringLiteral("%1补丁已卸载，%2 个文件已验证。").arg(manifest.name).arg(total);
    if (preserved)
        message += QStringLiteral("\n已保留 %1 个安装后修改的文件：%2").arg(preserved)
                       .arg(QDir::toNativeSeparators(paths.recovery(journal)));
    if (!cleaned)
        message += QStringLiteral("\n卸载已提交，事务清理待重试：%1").arg(error);
    return result(log, true, message);
}

OperationResult PatchManager::recover(const Progress &progress) const
{
    const OperationLogger log(m_appDir, QStringLiteral("patch"));
    const Paths paths{QDir(m_dataDir), QDir(m_clientDir)};
    log.write(QStringLiteral("开始恢复"), paths.journal());
    QString error;
    if (!dataAvailable(paths, &error))
        return result(log, false, error);
    QLockFile lock(paths.data.filePath(QStringLiteral("patch.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0))
        return result(log, false, QStringLiteral("共享客户端正在被其他 AutoPy 实例操作，或补丁目录不可写。"));
    if (!resolveJournal(paths, progress, log, &error))
        return result(log, false, QStringLiteral("补丁恢复未完成：%1\n%2").arg(paths.journal(), error));
    return result(log, true, QStringLiteral("补丁事务已恢复。"));
}
