#include "VersionRegistry.h"
#include "FileOperations.h"

#include <QDir>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QProcess>
#include <QDirIterator>
#include <QLockFile>
#include <QStandardPaths>

namespace {
bool hasClientFiles(const QString &directory)
{
    auto hasFile = [](const QString &directory, const QStringList &patterns) {
        QDirIterator files(directory, patterns, QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            files.next();
            if (files.fileInfo().size() > 0)
                return true;
        }
        return false;
    };
    return hasFile(QDir(directory).filePath(QStringLiteral("data")),
                   {"*.wzl", "*.wil", "*.wis", "*.pak"}) &&
           hasFile(QDir(directory).filePath(QStringLiteral("Map")), {"*.map"});
}

bool extractArchive(const QString &appDir, const QString &directory, const QStringList &archives,
                    bool overwrite, QString *error)
{
    if (archives.size() != 1) {
        *error = QStringLiteral("目录中应保留一个完整 RAR 压缩包：%1").arg(directory);
        return false;
    }
    QString extractor;
    bool sevenZip = false;
    const QStringList candidates = {
        QDir(appDir).filePath(QStringLiteral("WinRAR/UnRAR.exe")),
        QDir(appDir).filePath(QStringLiteral("tools/UnRAR.exe")),
        QDir(appDir).filePath(QStringLiteral("7z.exe")),
        QDir(appDir).filePath(QStringLiteral("tools/7z.exe")),
        QStringLiteral("C:/Program Files/WinRAR/UnRAR.exe"),
        QStringLiteral("C:/Program Files/WinRAR/WinRAR.exe"),
        QStringLiteral("C:/Program Files (x86)/WinRAR/UnRAR.exe"),
        QStringLiteral("C:/Program Files (x86)/WinRAR/WinRAR.exe"),
        QStandardPaths::findExecutable(QStringLiteral("UnRAR.exe")),
        QStandardPaths::findExecutable(QStringLiteral("7z.exe")),
        QStandardPaths::findExecutable(QStringLiteral("7zz.exe"))};
    for (const QString &candidate : candidates) {
        if (QFileInfo(candidate).isFile()) {
            extractor = candidate;
            sevenZip = QFileInfo(candidate).fileName().compare(QStringLiteral("7z.exe"), Qt::CaseInsensitive) == 0 ||
                       QFileInfo(candidate).fileName().compare(QStringLiteral("7zz.exe"), Qt::CaseInsensitive) == 0;
            break;
        }
    }
    if (extractor.isEmpty()) {
        *error = QStringLiteral("未找到 WinRAR/UnRAR，请安装后重试。\n%1").arg(directory);
        return false;
    }
    const QString archive = QDir(directory).filePath(archives.first());
    QProcess process;
    process.setWorkingDirectory(directory);
    QStringList arguments;
    if (sevenZip) {
        arguments << QStringLiteral("x") << QStringLiteral("-y")
                  << (overwrite ? QStringLiteral("-aoa") : QStringLiteral("-aos"))
                  << archive << (QStringLiteral("-o") + QDir::toNativeSeparators(directory));
    } else {
        arguments << QStringLiteral("x")
                  << (overwrite ? QStringLiteral("-o+") : QStringLiteral("-o-"))
                  << QStringLiteral("-y") << QStringLiteral("-p-") << archive
                  << (QDir::toNativeSeparators(directory) + QLatin1Char('\\'));
    }
    process.start(extractor, arguments);
    if (!process.waitForStarted() || !process.waitForFinished(-1) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        *error = QStringLiteral("自动解压失败：%1\n%2").arg(archive,
            process.errorString() + QLatin1Char('\n') +
            QString::fromLocal8Bit(process.readAllStandardError() + process.readAllStandardOutput()));
        return false;
    }
    return true;
}

QString configuredPath(const QJsonObject &object, const QString &key, QStringList *invalid)
{
    QString path = object.value(key).toString();
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (!FileOperations::isRelativePath(path)) {
        invalid->append(key);
        return {};
    }
    return path;
}

void inspectPackage(VersionInfo *version)
{
    version->archives = QDir(version->package).entryList(
        {QStringLiteral("*.rar")}, QDir::Files, QDir::Name);
    version->awaitingExtraction = !version->archives.isEmpty() &&
        (!QFileInfo(version->serverExe).isFile() || !QFileInfo(version->remoteLauncher).isFile() ||
         !QFileInfo(QDir(version->patchDir).filePath(version->clientExe)).isFile());
    if (version->awaitingExtraction) {
        version->issues.clear();
        version->issues << QStringLiteral("版本压缩包尚未解压，选择后将自动解压：%1")
                               .arg(version->archives.join(QStringLiteral("、")));
    }
}

QJsonObject versionConfig(const VersionInfo &version, const QString &collection)
{
    const QDir package(version.package);
    return QJsonObject{{"id", version.id}, {"name", version.name},
        {"packageDir", QDir(collection).relativeFilePath(version.package)},
        {"serverDir", package.relativeFilePath(version.serverDir)},
        {"serverExe", QDir(version.serverDir).relativeFilePath(version.serverExe)},
        {"patchDir", package.relativeFilePath(version.patchDir)},
        {"remoteLauncher", package.relativeFilePath(version.remoteLauncher)},
        {"clientExe", version.clientExe}, {"enabled", version.enabled}, {"autoDetected", true}};
}

void addDiscoveredVersions(const QString &collection, const QSet<QString> &configuredPackages,
                           QSet<QString> ids, QVector<VersionInfo> *versions)
{
    const QString suffix = QStringLiteral("合击单机");
    const QString patchSuffix = QStringLiteral("补丁");
    for (const QFileInfo &entry : QDir(collection).entryInfoList(
             {QStringLiteral("*合击单机")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        const QString package = entry.absoluteFilePath();
        if (configuredPackages.contains(package.toCaseFolded()) || FileOperations::isLink(package))
            continue;

        const QDir directory(package);
        VersionInfo version;
        version.package = package;
        version.name = entry.fileName().chopped(suffix.size()) + QStringLiteral("合击");
        version.patchDir = directory.filePath(version.name + patchSuffix);
        if (!QFileInfo(version.patchDir).isDir()) {
            const QStringList matches = directory.entryList({QStringLiteral("*补丁")}, QDir::Dirs);
            if (matches.size() == 1)
                version.patchDir = directory.filePath(matches.first());
        }
        if (FileOperations::isLink(version.patchDir))
            continue;
        const QDir patch(version.patchDir);
        const QString preferred = version.name + QStringLiteral(".exe");
        const QStringList launchers = patch.entryList({QStringLiteral("*.exe")}, QDir::Files);
        if (QFileInfo(patch.filePath(preferred)).isFile())
            version.clientExe = preferred;
        else if (launchers.size() == 1)
            version.clientExe = launchers.first();
        else {
            version.clientExe = preferred;
            version.issues << QStringLiteral("补丁目录应包含一个配套登录器：%1").arg(version.patchDir);
        }

        const QString serverName = entry.fileName().chopped(suffix.size()) + QStringLiteral("服务端");
        const QDir server(directory.filePath(serverName));
        const QString gameCenter = QStringLiteral("GameCenter.exe");
        version.serverDir = server.filePath(QStringLiteral("MirServer"));
        if (QFileInfo(server.filePath(gameCenter)).isFile())
            version.serverDir = server.absolutePath();
        version.serverExe = QDir(version.serverDir).filePath(gameCenter);
        version.remoteLauncher = directory.filePath(QStringLiteral("PSERVER/登录器远程配置服务器.exe"));
        version.legacyServerRoots << QStringLiteral("D:\\MirServer");
        for (const QString &file : {version.serverExe, version.remoteLauncher}) {
            if (!QFileInfo(file).isFile())
                version.issues << QStringLiteral("缺少文件：%1").arg(QDir::toNativeSeparators(file));
        }
        inspectPackage(&version);
        version.id = QStringLiteral("auto-") + QString::fromLatin1(QCryptographicHash::hash(
            entry.fileName().toCaseFolded().toUtf8(), QCryptographicHash::Sha256).toHex());
        if (!ids.contains(version.id)) {
            ids.insert(version.id);
            versions->append(version);
        }
    }
}
}

VersionRegistry::VersionRegistry(const QString &appDir) : m_appDir(appDir)
{
}

QString VersionRegistry::collectionDir() const
{
    return QDir(m_appDir).filePath(QStringLiteral("合击集合版本"));
}

QString VersionRegistry::clientDir() const
{
    return QDir(collectionDir()).filePath(QStringLiteral("客户端_原始"));
}

QString VersionRegistry::configPath() const
{
    return QDir(m_appDir).filePath(QStringLiteral("config/combined_versions.json"));
}

bool VersionRegistry::clientNeedsPreparation() const
{
    if (QDir(clientDir()).entryList({QStringLiteral("*.rar")}, QDir::Files).isEmpty())
        return false;
    QFile state(QDir(m_appDir).filePath(QStringLiteral("config/base_client.json")));
    if (!state.open(QIODevice::ReadOnly))
        return true;
    const QJsonObject document = QJsonDocument::fromJson(state.readAll()).object();
    return document.value(QStringLiteral("schemaVersion")).toInt() != 1 ||
           document.value(QStringLiteral("state")).toString() != QStringLiteral("ready") ||
           !hasClientFiles(clientDir());
}

bool VersionRegistry::prepareClient(QString *error) const
{
    if (!clientNeedsPreparation())
        return true;
    const QString statePath = QDir(m_appDir).filePath(QStringLiteral("config/base_client.json"));
    if (!QDir().mkpath(QFileInfo(statePath).absolutePath())) {
        *error = QStringLiteral("无法创建原始客户端状态目录：%1").arg(statePath);
        return false;
    }
    QLockFile lock(statePath + QStringLiteral(".lock"));
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) {
        *error = QStringLiteral("其他 AutoPy 进程正在准备原始客户端，请稍后重试。");
        return false;
    }
    if (!clientNeedsPreparation())
        return true;
    // An interrupted extraction must finish successfully before it can be marked ready.
    const bool interrupted = QFileInfo::exists(statePath);
    QJsonObject state{{"schemaVersion", 1}, {"state", "extracting"},
        {"clientDir", QDir(m_appDir).relativeFilePath(clientDir())}};
    const QStringList archives = QDir(clientDir()).entryList({QStringLiteral("*.rar")}, QDir::Files, QDir::Name);
    if (!FileOperations::write(statePath, QJsonDocument(state).toJson(), error) ||
        !extractArchive(m_appDir, clientDir(), archives, interrupted, error))
        return false;
    if (!hasClientFiles(clientDir())) {
        *error = QStringLiteral("原始客户端解压完成，但缺少 data 素材或 Map 地图：%1").arg(clientDir());
        return false;
    }
    state.insert(QStringLiteral("state"), QStringLiteral("ready"));
    return FileOperations::write(statePath, QJsonDocument(state).toJson(), error);
}

bool VersionRegistry::reload(QString *error)
{
    QByteArray bytes;
    if (QFileInfo::exists(configPath())) {
        if (!FileOperations::read(configPath(), &bytes, error))
            return false;
    } else {
        bytes = "{\"schemaVersion\":1,\"versions\":[]}";
    }
    QJsonParseError parseError;
    QJsonObject document = QJsonDocument::fromJson(bytes, &parseError).object();
    if (parseError.error != QJsonParseError::NoError ||
        document.value(QStringLiteral("schemaVersion")).toInt() != 1 ||
        !document.value(QStringLiteral("versions")).isArray()) {
        *error = QStringLiteral("版本配置无效：%1\n%2").arg(configPath(),
            parseError.error == QJsonParseError::NoError
                ? QStringLiteral("需要 schemaVersion=1 和 versions 数组。") : parseError.errorString());
        return false;
    }

    QVector<VersionInfo> versions;
    QSet<QString> ids;
    QSet<QString> configuredPackages;
    QVector<VersionInfo> discovered;
    addDiscoveredVersions(collectionDir(), {}, {}, &discovered);
    const QJsonArray array = document.value(QStringLiteral("versions")).toArray();
    QJsonArray persisted = array;
    bool changed = !QFileInfo::exists(configPath());
    for (int index = 0; index < array.size(); ++index) {
        const QJsonObject item = array.at(index).toObject();
        VersionInfo version;
        version.id = item.value(QStringLiteral("id")).toString().trimmed();
        version.name = item.value(QStringLiteral("name")).toString().trimmed();
        QStringList invalid;
        static const QRegularExpression idPattern(QStringLiteral("^[a-zA-Z0-9_-]+$"));
        if (!idPattern.match(version.id).hasMatch() || ids.contains(version.id.toCaseFolded()))
            invalid << QStringLiteral("id");
        if (version.name.isEmpty())
            invalid << QStringLiteral("name");
        if (!item.value(QStringLiteral("enabled")).isBool())
            invalid << QStringLiteral("enabled");
        const QString package = configuredPath(item, QStringLiteral("packageDir"), &invalid);
        if (!package.isEmpty())
            configuredPackages.insert(QDir(collectionDir()).absoluteFilePath(package).toCaseFolded());
        const QString server = configuredPath(item, QStringLiteral("serverDir"), &invalid);
        const QString exe = configuredPath(item, QStringLiteral("serverExe"), &invalid);
        const QString patch = configuredPath(item, QStringLiteral("patchDir"), &invalid);
        const QString remote = configuredPath(item, QStringLiteral("remoteLauncher"), &invalid);
        version.clientExe = configuredPath(item, QStringLiteral("clientExe"), &invalid);
        if (!exe.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive) ||
            !remote.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive) ||
            !version.clientExe.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive))
            invalid << QStringLiteral("serverExe / remoteLauncher / clientExe");
        const QJsonValue legacy = item.value(QStringLiteral("legacyServerRoots"));
        if (!legacy.isUndefined() && !legacy.isArray())
            invalid << QStringLiteral("legacyServerRoots");
        version.legacyServerRoots << QStringLiteral("D:\\MirServer");
        static const QRegularExpression driveRoot(QStringLiteral("^[A-Za-z]:/[^/]+(?:/[^/]+)*$"));
        for (const QJsonValue &root : legacy.toArray()) {
            const QString candidate = QDir::fromNativeSeparators(root.toString());
            if (!driveRoot.match(candidate).hasMatch() ||
                !FileOperations::isRelativePath(candidate.mid(3))) {
                invalid << QStringLiteral("legacyServerRoots");
                break;
            }
            version.legacyServerRoots << QDir::toNativeSeparators(candidate);
        }
        if (!invalid.isEmpty()) {
            version.issues << QStringLiteral("配置错误（第 %1 项）：%2")
                                  .arg(index + 1).arg(invalid.join(QStringLiteral("、")));
            version.enabled = false;
            version.id.clear();
            if (version.name.isEmpty())
                version.name = QStringLiteral("配置项 %1").arg(index + 1);
            versions.append(version);
            continue;
        }
        ids.insert(version.id.toCaseFolded());
        version.enabled = item.value(QStringLiteral("enabled")).toBool();
        version.package = QDir(collectionDir()).filePath(package);
        version.serverDir = QDir(version.package).filePath(server);
        version.serverExe = QDir(version.serverDir).filePath(exe);
        version.patchDir = QDir(version.package).filePath(patch);
        version.remoteLauncher = QDir(version.package).filePath(remote);
        if (!version.enabled)
            version.issues << QStringLiteral("已在配置中禁用。");
        if (!QFileInfo(version.package).isDir())
            version.issues << QStringLiteral("缺少版本目录：%1").arg(QDir::toNativeSeparators(version.package));
        for (const QString &file : {version.serverExe, version.remoteLauncher,
                                    QDir(version.patchDir).filePath(version.clientExe)}) {
            if (!QFileInfo(file).isFile())
                version.issues << QStringLiteral("缺少文件：%1").arg(QDir::toNativeSeparators(file));
        }
        // Re-evaluate generated paths after extraction, retaining the stable ID and user settings.
        if (item.value(QStringLiteral("autoDetected")).toBool()) {
            for (const VersionInfo &candidate : discovered) {
                if (candidate.package.compare(version.package, Qt::CaseInsensitive) == 0) {
                    const QString id = version.id;
                    const QString name = version.name;
                    const bool enabled = version.enabled;
                    const QStringList roots = version.legacyServerRoots;
                    version = candidate;
                    version.id = id;
                    version.name = name;
                    version.enabled = enabled;
                    version.legacyServerRoots = roots;
                    QJsonObject updated = item;
                    const QJsonObject paths = versionConfig(version, collectionDir());
                    for (auto it = paths.begin(); it != paths.end(); ++it)
                        updated.insert(it.key(), it.value());
                    if (updated != item) {
                        persisted.replace(index, updated);
                        changed = true;
                    }
                    break;
                }
            }
        }
        inspectPackage(&version);
        versions.append(version);
    }
    const int configuredCount = versions.size();
    addDiscoveredVersions(collectionDir(), configuredPackages, ids, &versions);
    for (int i = configuredCount; i < versions.size(); ++i) {
        persisted.append(versionConfig(versions.at(i), collectionDir()));
        changed = true;
    }
    if (changed) {
        document.insert(QStringLiteral("versions"), persisted);
        if (!FileOperations::write(configPath(), QJsonDocument(document).toJson(), error))
            return false;
    }
    m_versions = versions;
    return true;
}

QVariantList VersionRegistry::choices() const
{
    QVariantList result;
    result.append(QVariantMap{{QStringLiteral("name"), QStringLiteral("请选择版本")},
                              {QStringLiteral("id"), QString()}, {QStringLiteral("selectable"), true}});
    for (const VersionInfo &version : m_versions) {
        const bool selectable = version.enabled && QFileInfo(version.package).isDir();
        const QString state = version.id.isEmpty() ? QStringLiteral("（配置错误）")
            : !version.enabled ? QStringLiteral("（禁用）")
            : version.awaitingExtraction ? QStringLiteral("（待解压）")
            : !version.issues.isEmpty() ? QStringLiteral("（不完整）") : QString();
        result.append(QVariantMap{{QStringLiteral("name"), version.name + state},
                                  {QStringLiteral("id"), version.id},
                                  {QStringLiteral("selectable"), selectable},
                                  {QStringLiteral("details"), version.issues.join(QLatin1Char('\n'))}});
    }
    return result;
}

bool VersionRegistry::extractVersion(const QString &id, QString *error)
{
    VersionInfo *selected = nullptr;
    for (VersionInfo &candidate : m_versions) {
        if (candidate.id == id) { selected = &candidate; break; }
    }
    if (!selected || selected->archives.isEmpty() || !selected->awaitingExtraction)
        return true;

    const QString package = selected->package;
    if (!extractArchive(m_appDir, package, selected->archives, false, error))
        return false;
    QString reloadError;
    if (!reload(&reloadError)) {
        *error = QStringLiteral("解压完成但刷新版本失败：%1").arg(reloadError);
        return false;
    }
    const VersionInfo *refreshed = find(id);
    if (!refreshed || refreshed->awaitingExtraction || !refreshed->issues.isEmpty()) {
        *error = QStringLiteral("解压完成，但未识别到完整版本结构：%1\n%2").arg(package,
            refreshed ? refreshed->issues.join(QLatin1Char('\n')) : QString());
        return false;
    }
    return true;
}

const VersionInfo *VersionRegistry::find(const QString &id) const
{
    if (id.isEmpty())
        return nullptr;
    for (const VersionInfo &version : m_versions) {
        if (version.id == id && version.enabled && QFileInfo(version.package).isDir())
            return &version;
    }
    return nullptr;
}
