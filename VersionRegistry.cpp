#include "VersionRegistry.h"
#include "FileOperations.h"
#include "VersionPackageCleaner.h"
#include "OperationLogger.h"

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
#include <QTextCodec>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
void reportProgress(const VersionRegistry::Progress &progress, const QString &phase, const QString &message,
                    int status, qint64 completed = 0, qint64 total = 0)
{
    if (progress) progress(phase, message, status, completed, total);
}

bool packageMissing(const QString &path)
{
#ifdef Q_OS_WIN
    const QString native = QDir::toNativeSeparators(path);
    if (GetFileAttributesW(reinterpret_cast<LPCWSTR>(native.utf16())) != INVALID_FILE_ATTRIBUTES)
        return false;
    const DWORD error = GetLastError();
    // 只清理明确不存在的目录，不能把无权读取等情况当作用户已删除版本。
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
#else
    return !QFileInfo::exists(path) && !FileOperations::isLink(path);
#endif
}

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

QString archiveTool(const QString &appDir, bool *sevenZip)
{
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
            *sevenZip = QFileInfo(candidate).fileName().compare(QStringLiteral("7z.exe"), Qt::CaseInsensitive) == 0 ||
                       QFileInfo(candidate).fileName().compare(QStringLiteral("7zz.exe"), Qt::CaseInsensitive) == 0;
            return candidate;
        }
    }
    return {};
}

QStringList preservedVersionFiles()
{
    return VersionPackageCleaner::preservedFiles();
}

QString archiveFailureDetails(QProcess &process)
{
    const auto decode = [&](const QByteArray &bytes) {
        return process.arguments().contains(QStringLiteral("-scu"))
            ? QTextCodec::codecForName("UTF-16LE")->toUnicode(bytes) : QString::fromLocal8Bit(bytes);
    };
    QString details = QStringLiteral("工具：%1\n退出码：%2")
        .arg(process.program(), process.error() == QProcess::FailedToStart
            ? QStringLiteral("程序未启动") : QString::number(process.exitCode()));
    if (process.error() != QProcess::UnknownError)
        details += QStringLiteral("\n进程错误：") + process.errorString();
    const QString output = decode(process.readAllStandardError()) + QLatin1Char('\n') + decode(process.readAllStandardOutput());
    details += QStringLiteral("\n工具返回内容：\n") + (output.trimmed().isEmpty() ? QStringLiteral("未返回输出。") : output.trimmed());
    return details;
}

bool extractArchive(const QString &appDir, const QString &directory, const QStringList &archives,
                    bool overwrite, QString *error, bool preserveVersionFiles = false,
                    const VersionRegistry::Progress &progress = {})
{
    if (archives.size() != 1) {
        *error = QStringLiteral("目录中应保留一个完整 RAR 压缩包：%1").arg(directory);
        return false;
    }
    bool sevenZip = false;
    const QString extractor = archiveTool(appDir, &sevenZip);
    if (extractor.isEmpty()) {
        *error = QStringLiteral("未找到 WinRAR/UnRAR，请安装后重试。\n%1").arg(directory);
        return false;
    }
    const QString archive = QDir(directory).filePath(archives.first());
    reportProgress(progress, QStringLiteral("extract"), QStringLiteral("正在解压 %1，请稍候…").arg(archives.first()), 1);
    QProcess process;
    process.setWorkingDirectory(directory);
    QStringList arguments;
    QStringList exclusions;
    if (preserveVersionFiles) {
        for (const QString &name : preservedVersionFiles())
            if (QFileInfo::exists(QDir(directory).filePath(name)))
                exclusions.append((sevenZip ? QStringLiteral("-x!") : QStringLiteral("-x")) + name);
    }
    if (sevenZip) {
        arguments << QStringLiteral("x") << QStringLiteral("-y")
                  << (overwrite ? QStringLiteral("-aoa") : QStringLiteral("-aos"))
                  << exclusions
                  << archive << (QStringLiteral("-o") + QDir::toNativeSeparators(directory));
    } else {
        arguments << QStringLiteral("x")
                  << (overwrite ? QStringLiteral("-o+") : QStringLiteral("-o-"))
                  << QStringLiteral("-y") << QStringLiteral("-p-") << exclusions << archive
                  << (QDir::toNativeSeparators(directory) + QLatin1Char('\\'));
    }
    process.start(extractor, arguments);
    if (!process.waitForStarted() || !process.waitForFinished(-1) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        *error = QStringLiteral("操作：解压版本压缩包\n压缩包：%1\n目标目录：%2\n%3")
            .arg(QDir::toNativeSeparators(archive), QDir::toNativeSeparators(directory), archiveFailureDetails(process));
        return false;
    }
    reportProgress(progress, QStringLiteral("extract"), QStringLiteral("%1 解压完成。").arg(archives.first()), 2, 1, 1);
    return true;
}

QString reextractionMarker(const QString &package)
{
    return QDir(package).filePath(QStringLiteral(".autopy-reextract.json"));
}

bool validateArchiveForCleanup(const QString &appDir, const QString &package, const QStringList &archives,
                               QString *error, const VersionRegistry::Progress &progress)
{
    reportProgress(progress, QStringLiteral("validate"), QStringLiteral("正在校验版本压缩包和清理范围…"), 1);
    if (archives.size() != 1) {
        *error = QStringLiteral("目录中应保留一个完整 RAR 压缩包：%1").arg(package);
        return false;
    }
    bool sevenZip = false;
    const QString extractor = archiveTool(appDir, &sevenZip);
    const QString archive = QDir(package).filePath(archives.first());
    if (extractor.isEmpty() || FileOperations::isLink(archive)) {
        *error = QStringLiteral("找不到解压工具，或压缩包是重定向文件：%1").arg(archive);
        return false;
    }
    auto run = [&](const QStringList &arguments, QByteArray *output) {
        QProcess process;
        process.setWorkingDirectory(package);
        process.start(extractor, arguments);
        if (!process.waitForStarted() || !process.waitForFinished(-1) ||
            process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
            *error = QStringLiteral("操作：%1\n压缩包：%2\n目标目录：%3\n%4\n未清理版本，未开始解压。")
                .arg(arguments.first() == QStringLiteral("t") ? QStringLiteral("校验版本压缩包") : QStringLiteral("读取压缩包文件清单"),
                     QDir::toNativeSeparators(archive), QDir::toNativeSeparators(package), archiveFailureDetails(process));
            return false;
        }
        *output = process.readAllStandardOutput();
        return true;
    };
    QByteArray output;
    if (!run({QStringLiteral("t"), QStringLiteral("-p-"), archive}, &output)) return false;
    const QStringList arguments = sevenZip
        ? QStringList{QStringLiteral("l"), QStringLiteral("-slt"), QStringLiteral("-sccUTF-8"), QStringLiteral("-p-"), archive}
        : QStringList{QStringLiteral("lb"), QStringLiteral("-scu"), QStringLiteral("-p-"), archive};
    if (!run(arguments, &output)) return false;
    QString listing = sevenZip ? QString::fromUtf8(output) : QTextCodec::codecForName("UTF-16LE")->toUnicode(output);
    QSet<QString> roots;
    QSet<QString> rootKeys;
    bool entries = !sevenZip;
    for (QString line : listing.split(QLatin1Char('\n'))) {
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        if (line.startsWith(QChar(0xfeff))) line.remove(0, 1);
        if (sevenZip) {
            if (line == QStringLiteral("----------")) { entries = true; continue; }
            if (!entries || !line.startsWith(QStringLiteral("Path = "))) continue;
            line.remove(0, 7);
        }
        if (line.isEmpty()) continue;
        line.replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (line.endsWith(QLatin1Char('/'))) line.chop(1);
        if (!FileOperations::isRelativePath(line)) {
            *error = QStringLiteral("压缩包包含不安全路径，未清理版本：%1").arg(line);
            return false;
        }
        const QString root = line.section(QLatin1Char('/'), 0, 0);
        // 本地配置、过滤文件和源压缩包均不参与删除。
        if (preservedVersionFiles().contains(root, Qt::CaseInsensitive) ||
            root.endsWith(QStringLiteral(".rar"), Qt::CaseInsensitive)) {
            if (line.contains(QLatin1Char('/'))) {
                *error = QStringLiteral("压缩包的保留文件与目录冲突：%1").arg(line);
                return false;
            }
            continue;
        }
        if (!rootKeys.contains(root.toCaseFolded())) {
            rootKeys.insert(root.toCaseFolded());
            roots.insert(root);
        }
    }
    if (roots.isEmpty()) {
        *error = QStringLiteral("压缩包没有可清理的版本内容，未删除任何文件。");
        return false;
    }
    reportProgress(progress, QStringLiteral("validate"), QStringLiteral("压缩包校验通过。"), 2, 1, 1);
    return true;
}

bool cleanArchiveContents(const QString &appDir, const QString &package, const QStringList &archives,
                          QString *error, const VersionRegistry::Progress &progress = {})
{
    error->clear();
    if (!validateArchiveForCleanup(appDir, package, archives, error, progress)) return false;
    const OperationResult result = VersionPackageCleaner(appDir).clear(package, progress);
    if (!result.success) { *error = result.message; return false; }
    return FileOperations::write(reextractionMarker(package), "{\"state\":\"extracting\"}", error);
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
        (QFileInfo::exists(reextractionMarker(version->package)) || VersionPackageCleaner::hasPendingCleanup(version->package) ||
         !QFileInfo(version->serverExe).isFile() || !QFileInfo(version->remoteLauncher).isFile() ||
         version->patchDir.isEmpty() || version->clientExe.isEmpty() ||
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
        {"patchDir", version.patchDir.isEmpty() ? QString() : package.relativeFilePath(version.patchDir)},
        {"remoteLauncher", package.relativeFilePath(version.remoteLauncher)},
        {"clientExe", version.clientExe}, {"enabled", version.enabled}, {"autoDetected", true}};
}

void addDiscoveredVersions(const QString &collection, const QSet<QString> &configuredPackages,
                           QSet<QString> ids, QVector<VersionInfo> *versions)
{
    const QString suffix = QStringLiteral("Offline");
    const QString patchSuffix = QStringLiteral("补丁");
    for (const QFileInfo &entry : QDir(collection).entryInfoList(
             {QStringLiteral("*Offline")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        const QString package = entry.absoluteFilePath();
        if (entry.fileName().size() <= suffix.size() ||
            configuredPackages.contains(package.toCaseFolded()) || FileOperations::isLink(package))
            continue;

        const QDir directory(package);
        VersionInfo version;
        version.package = package;
        // 压缩包尚未解开时使用实际目录名，不猜测英文目录对应的中文版本名。
        version.name = entry.fileName();
        const QStringList patches = directory.entryList({QStringLiteral("*补丁")}, QDir::Dirs | QDir::NoDotAndDotDot);
        if (patches.size() == 1) {
            version.patchDir = directory.filePath(patches.first());
            if (FileOperations::isLink(version.patchDir))
                continue;
            const QString name = patches.first().chopped(patchSuffix.size());
            if (!name.isEmpty())
                version.name = name;
            const QDir patch(version.patchDir);
            const QString preferred = version.name + QStringLiteral(".exe");
            const QStringList launchers = patch.entryList({QStringLiteral("*.exe")}, QDir::Files);
            if (QFileInfo(patch.filePath(preferred)).isFile())
                version.clientExe = preferred;
            else if (launchers.size() == 1)
                version.clientExe = launchers.first();
            else
                version.issues << QStringLiteral("补丁目录未找到同名登录器，且无法唯一确定配套 EXE：%1").arg(version.patchDir);
        } else {
            version.issues << (patches.isEmpty()
                ? QStringLiteral("未找到补丁目录，版本根目录需要一个以“补丁”结尾的目录：%1").arg(package)
                : QStringLiteral("发现多个补丁目录，无法自动选择：%1。请保留一个或使用手工配置。").arg(patches.join(QStringLiteral("、"))));
        }

        const QString gameCenter = QStringLiteral("GameCenter.exe");
        version.serverDir = directory.filePath(QStringLiteral("MirServer"));
        version.serverExe = QDir(version.serverDir).filePath(gameCenter);
        version.remoteLauncher = directory.filePath(QStringLiteral("PSERVER/登录器远程配置服务器.exe"));
        version.legacyServerRoots << QStringLiteral("D:\\MirServer");
        for (const QString &file : {version.serverExe, version.remoteLauncher}) {
            if (!QFileInfo(file).isFile())
                version.issues << QStringLiteral("缺少文件：%1").arg(QDir::toNativeSeparators(file));
        }
        inspectPackage(&version);
        VersionRegistry::loadPathConfiguration(&version, false);
        version.id = QStringLiteral("auto-") + QString::fromLatin1(QCryptographicHash::hash(
            entry.fileName().toCaseFolded().toUtf8(), QCryptographicHash::Sha256).toHex());
        if (!ids.contains(version.id)) {
            ids.insert(version.id);
            versions->append(version);
        }
    }
}
}

const QStringList &VersionInfo::defaultPathFiles()
{
    static const QStringList files{QStringLiteral("Setup.ini"), QStringLiteral("Config.ini"),
                                   QStringLiteral("DBServer/dbsrc.ini"), QStringLiteral("Mir200/!Setup.txt")};
    return files;
}

QString VersionRegistry::pathConfigurationFileName()
{
    return QStringLiteral("path_replacement.json");
}

void VersionRegistry::loadPathConfiguration(VersionInfo *version, bool createMissing)
{
    version->pathReplacementFiles = VersionInfo::defaultPathFiles();
    version->pathConfigurationMessage.clear();
    version->pathConfigurationGenerated = false;
    const QString path = QDir(version->package).filePath(pathConfigurationFileName());
    if (!QFileInfo::exists(path)) {
        version->pathConfigurationMessage = QStringLiteral("未识别到路径配置文件，已按默认 4 个文件处理。");
        if (createMissing) {
            QString error;
            const QJsonObject defaults{{"schemaVersion", 1},
                {"displayName", version->name},
                {"files", QJsonArray::fromStringList(VersionInfo::defaultPathFiles())}};
            if (!FileOperations::write(path, QJsonDocument(defaults).toJson(), &error))
                version->pathConfigurationMessage += QStringLiteral("\n默认清单创建失败：") + error;
            else
                version->pathConfigurationGenerated = true;
        }
        return;
    }

    QByteArray bytes;
    QString error;
    QJsonParseError parseError;
    QJsonObject document;
    if (FileOperations::read(path, &bytes, &error)) {
        document = QJsonDocument::fromJson(bytes, &parseError).object();
        const QString displayName = document.value(QStringLiteral("displayName")).toString().trimmed();
        if (parseError.error == QJsonParseError::NoError && !displayName.isEmpty())
            version->name = displayName;
        if (parseError.error != QJsonParseError::NoError)
            error = parseError.errorString();
        else if (document.value(QStringLiteral("schemaVersion")).toInt() != 1 ||
                 !document.value(QStringLiteral("files")).isArray() || document.value(QStringLiteral("files")).toArray().isEmpty())
            error = QStringLiteral("需要 schemaVersion=1 和非空 files 数组。");
    }
    QStringList files;
    QSet<QString> seen;
    if (error.isEmpty()) {
        for (const QJsonValue &value : document.value(QStringLiteral("files")).toArray()) {
            const QString relative = QDir::fromNativeSeparators(value.toString());
            if (!FileOperations::isRelativePath(relative) || seen.contains(relative.toCaseFolded())) {
                error = QStringLiteral("files 必须是无重复的服务端相对文件路径，不能包含绝对路径或上级目录。");
                break;
            }
            seen.insert(relative.toCaseFolded());
            files.append(relative);
        }
    }
    if (!error.isEmpty()) {
        // 已存在但无效的清单不能被默认文件列表覆盖。
        version->pathReplacementFiles.clear();
        version->pathConfigurationMessage = QStringLiteral("路径配置文件无效：%1\n%2")
            .arg(QDir::toNativeSeparators(path), error);
        return;
    }
    version->pathReplacementFiles = files;
}

void VersionRegistry::refreshPathConfiguration(const QString &id)
{
    if (id.isEmpty()) return;
    for (VersionInfo &version : m_versions) {
        if (version.id != id) continue;
        if (!QFileInfo(version.package).isDir()) return;
        const bool generated = version.pathConfigurationGenerated;
        const QString notice = version.pathConfigurationMessage;
        loadPathConfiguration(&version, !version.awaitingExtraction);
        // 自动发现刚生成的默认清单，其首次选择仍需提示曾使用默认配置。
        if (generated && version.pathConfigurationMessage.isEmpty() && version.pathReplacementFiles == VersionInfo::defaultPathFiles())
            version.pathConfigurationMessage = notice;
        version.pathConfigurationGenerated = false;
        return;
    }
}

VersionRegistry::VersionRegistry(const QString &appDir) : m_appDir(appDir)
{
}

QString VersionRegistry::collectionDir() const
{
    return QDir(m_appDir).filePath(QStringLiteral("cqbb"));
}

QString VersionRegistry::clientDir() const
{
    return QDir(collectionDir()).filePath(QStringLiteral("client"));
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
    reportProgress(m_progress, QStringLiteral("client"), QStringLiteral("正在准备并解压原始客户端，请稍候…"), 1);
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
    if (!FileOperations::write(statePath, QJsonDocument(state).toJson(), error)) return false;
    reportProgress(m_progress, QStringLiteral("client"), QStringLiteral("原始客户端准备完成。"), 2, 1, 1);
    return true;
}

bool VersionRegistry::reload(QString *error, bool createPathConfigurations)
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
    QSet<int> removedPackages;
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
        if (!package.isEmpty()) {
            const QString path = QDir(collectionDir()).filePath(package);
            // 根目录已删除时同步移除旧记录；目录仍在则继续检查完整性和配置字段。
            if (packageMissing(path)) {
                removedPackages.insert(index);
                changed = true;
                continue;
            }
        }
        if (!package.isEmpty())
            configuredPackages.insert(QDir(collectionDir()).absoluteFilePath(package).toCaseFolded());
        const VersionInfo *detected = nullptr;
        if (item.value(QStringLiteral("autoDetected")).toBool() && !package.isEmpty()) {
            for (const VersionInfo &candidate : discovered) {
                if (candidate.package.compare(QDir(collectionDir()).filePath(package), Qt::CaseInsensitive) == 0) {
                    detected = &candidate;
                    break;
                }
            }
        }
        const QString server = configuredPath(item, QStringLiteral("serverDir"), &invalid);
        const QString exe = configuredPath(item, QStringLiteral("serverExe"), &invalid);
        // 自动发现但尚未解压或存在歧义时，未知路径保留为空，由检测结果说明原因。
        const QString patch = detected && item.value(QStringLiteral("patchDir")).toString().isEmpty()
            ? QString() : configuredPath(item, QStringLiteral("patchDir"), &invalid);
        const QString remote = configuredPath(item, QStringLiteral("remoteLauncher"), &invalid);
        version.clientExe = detected && item.value(QStringLiteral("clientExe")).toString().isEmpty()
            ? QString() : configuredPath(item, QStringLiteral("clientExe"), &invalid);
        if (!exe.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive) ||
            !remote.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive) ||
            (!(detected && version.clientExe.isEmpty()) &&
             !version.clientExe.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)))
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
        version.patchDir = patch.isEmpty() ? QString() : QDir(version.package).filePath(patch);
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
        // 解压后重新识别实际路径，保留已有 ID、显示名称、禁用状态和旧根路径设置。
        if (detected) {
            const QString id = version.id;
            const QString name = version.name.compare(QFileInfo(version.package).fileName(), Qt::CaseInsensitive) == 0
                ? detected->name : version.name;
            const bool enabled = version.enabled;
            const QStringList roots = version.legacyServerRoots;
            version = *detected;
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
        }
        inspectPackage(&version);
        versions.append(version);
    }
    const int configuredCount = versions.size();
    for (int index = array.size() - 1; index >= 0; --index)
        if (removedPackages.contains(index)) persisted.removeAt(index);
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
    for (VersionInfo &version : versions) {
        if (!version.package.isEmpty() && QFileInfo(version.package).isDir())
            loadPathConfiguration(&version, createPathConfigurations && !version.awaitingExtraction);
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
    const QString marker = reextractionMarker(package);
    const bool pendingCleanup = VersionPackageCleaner::hasPendingCleanup(package);
    const bool retry = QFileInfo::exists(marker) || pendingCleanup;
    if (retry) {
        QByteArray state;
        if (QFileInfo::exists(marker) && !FileOperations::read(marker, &state, error)) return false;
        const QString phase = pendingCleanup ? QStringLiteral("cleaning")
            : QJsonDocument::fromJson(state).object().value(QStringLiteral("state")).toString();
        if (phase != QStringLiteral("cleaning") && phase != QStringLiteral("extracting")) {
            *error = QStringLiteral("重新解压状态无效，未继续解压：%1").arg(marker);
            return false;
        }
        // 无论中断发生在清理还是解压阶段，存在任何残留都必须重新清空后再解压。
        QStringList remaining;
        const bool listed = VersionPackageCleaner::listRemovable(package, &remaining, error);
        if ((phase == QStringLiteral("cleaning") || !listed || !remaining.isEmpty()) &&
            !cleanArchiveContents(m_appDir, package, selected->archives, error, m_progress)) return false;
        OperationLogger(m_appDir, QStringLiteral("version"), selected->name).write(
            QStringLiteral("开始重新解压"), QStringLiteral("已确认保留名单外残留 0 项。"));
    }
    // 从解压命令中排除已有配置和过滤文件，进程意外退出也不会被包内旧内容覆盖。
    if (!extractArchive(m_appDir, package, selected->archives, retry, error, true, m_progress))
        return false;
    if (retry && !QFile::remove(marker)) {
        *error = QStringLiteral("无法清除重新解压状态：%1").arg(marker);
        return false;
    }
    QString reloadError;
    if (!reload(&reloadError, false)) {
        *error = QStringLiteral("解压完成但刷新版本失败：%1").arg(reloadError);
        return false;
    }
    const VersionInfo *refreshed = find(id);
    if (!refreshed || refreshed->awaitingExtraction || !refreshed->issues.isEmpty()) {
        *error = QStringLiteral("解压完成，但未识别到完整版本结构：%1\n%2").arg(package,
            refreshed ? refreshed->issues.join(QLatin1Char('\n')) : QString());
        if (retry) {
            QString markerError;
            if (!FileOperations::write(marker, "{\"state\":\"extracting\"}", &markerError))
                *error += QLatin1Char('\n') + markerError;
        }
        return false;
    }
    return true;
}

bool VersionRegistry::reextractVersion(const QString &id, QString *error)
{
    error->clear();
    const VersionInfo *selected = find(id);
    if (!selected || selected->awaitingExtraction || !selected->issues.isEmpty()) {
        *error = QStringLiteral("请先成功选择并完成版本解压和路径配置。");
        return false;
    }
    const QString package = selected->package;
    if (!cleanArchiveContents(m_appDir, package, selected->archives, error, m_progress)) return false;
    if (!reload(error, false)) return false;
    return prepareClient(error) && extractVersion(id, error);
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
