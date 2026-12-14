#include "VersionPackageCleaner.h"
#include "VersionRegistry.h"
#include "ProcessLauncher.h"
#include "OperationLogger.h"
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTemporaryDir>
#include <algorithm>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shellapi.h>
#include <shlobj.h>
#endif

namespace {
void reportProgress(const VersionPackageCleaner::Progress &progress, const QString &phase, const QString &message,
                    int status, qint64 completed = 0, qint64 total = 0)
{
    if (progress) progress(phase, message, status, completed, total);
}
QString cleanupJournal(const QString &package)
{
    return QDir(package).filePath(QStringLiteral(".autopy-package-cleanup.json"));
}
bool removalError(const QString &path, unsigned long code, QString *error, bool *needsAdministrator,
                  const QString &operation)
{
    *needsAdministrator = code == 5 || code == 1314;
    QString reason;
#ifdef Q_OS_WIN
    wchar_t buffer[2048]{};
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, buffer, 2048, nullptr);
    reason = QString::fromWCharArray(buffer, int(length)).trimmed();
#endif
    if (code == 32 || code == 33) reason = QStringLiteral("文件被其他程序占用。\n") + reason;
    *error = QStringLiteral("操作：%1\n文件路径：%2\n原因：%3\nWindows 错误码：%4\n已停止清理。")
        .arg(operation, QDir::toNativeSeparators(path), reason).arg(code);
    return false;
}

bool packageCleanupEntries(const QString &package, QStringList *entries, QString *error, bool *needsAdministrator)
{
    entries->clear();
#ifdef Q_OS_WIN
    WIN32_FIND_DATAW data{};
    const QString pattern = QDir::toNativeSeparators(QDir(package).filePath(QStringLiteral("*")));
    const HANDLE search = FindFirstFileW(reinterpret_cast<LPCWSTR>(pattern.utf16()), &data);
    if (search == INVALID_HANDLE_VALUE) {
        const DWORD code = GetLastError();
        return code == ERROR_FILE_NOT_FOUND || removalError(package, code, error, needsAdministrator, QStringLiteral("读取版本目录"));
    }
    do {
        const QString name = QString::fromWCharArray(data.cFileName);
        if (name != QStringLiteral(".") && name != QStringLiteral("..") &&
            !VersionPackageCleaner::preservedFiles().contains(name, Qt::CaseInsensitive) &&
            !name.endsWith(QStringLiteral(".rar"), Qt::CaseInsensitive)) entries->append(name);
    } while (FindNextFileW(search, &data));
    const DWORD code = GetLastError();
    FindClose(search);
    if (code != ERROR_NO_MORE_FILES) return removalError(package, code, error, needsAdministrator, QStringLiteral("枚举版本目录内容"));
#else
    for (const QString &name : QDir(package).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot))
        if (!VersionPackageCleaner::preservedFiles().contains(name, Qt::CaseInsensitive) &&
            !name.endsWith(QStringLiteral(".rar"), Qt::CaseInsensitive)) entries->append(name);
    Q_UNUSED(error)
    Q_UNUSED(needsAdministrator)
#endif
    return true;
}

bool clearRemovalReadOnly(const QString &path, QString *error, bool *needsAdministrator)
{
#ifdef Q_OS_WIN
    const QString native = QDir::toNativeSeparators(path);
    const auto name = reinterpret_cast<LPCWSTR>(native.utf16());
    const DWORD attributes = GetFileAttributesW(name);
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return removalError(path, GetLastError(), error, needsAdministrator, QStringLiteral("读取文件或目录属性"));
    if ((attributes & FILE_ATTRIBUTE_READONLY) && !SetFileAttributesW(name, attributes & ~FILE_ATTRIBUTE_READONLY))
        return removalError(path, GetLastError(), error, needsAdministrator, QStringLiteral("清除文件或目录的只读属性"));
#else
    Q_UNUSED(path)
    Q_UNUSED(error)
    Q_UNUSED(needsAdministrator)
#endif
    return true;
}

bool clearLocally(const QString &appDir, const QString &package,
                                 QString *error, bool *needsAdministrator, const VersionPackageCleaner::Progress &progress = {})
{
    reportProgress(progress, QStringLiteral("cleanupCheck"), QStringLiteral("正在检查版本清理范围…"), 1);
    const QDir collection(QDir(appDir).filePath(QStringLiteral("cqbb")));
    const QString relativePackage = collection.relativeFilePath(package);
    // 删除范围只能是 cqbb 中一个实际版本目录，拒绝根目录和重定向目录。
    if (!FileOperations::isRelativePath(relativePackage) || relativePackage.contains(QLatin1Char('/')) ||
        !QFileInfo(package).isDir() || FileOperations::isLink(collection.absolutePath()) ||
        FileOperations::isLink(package) || relativePackage.compare(QStringLiteral("client"), Qt::CaseInsensitive) == 0 ||
        relativePackage.compare(QStringLiteral("PatchData"), Qt::CaseInsensitive) == 0) {
        *error = QStringLiteral("无法确认版本清理目录：%1").arg(package);
        return false;
    }
#ifdef Q_OS_WIN
    const QString nativePackage = QDir::toNativeSeparators(package);
    const HANDLE packageHandle = CreateFileW(reinterpret_cast<LPCWSTR>(nativePackage.utf16()),
        FILE_LIST_DIRECTORY | FILE_ADD_FILE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (packageHandle == INVALID_HANDLE_VALUE)
        return removalError(package, GetLastError(), error, needsAdministrator, QStringLiteral("检查版本目录读写权限"));
    CloseHandle(packageHandle);
#endif
    reportProgress(progress, QStringLiteral("delete"), QStringLiteral("正在统计待删除的文件和目录…"), 1);
    // 清理仅依赖版本目录和保留名单，不启动或校验解压程序。
    reportProgress(progress, QStringLiteral("cleanupCheck"), QStringLiteral("版本清理范围检查通过。"), 2, 1, 1);
    QStringList currentEntries;
    if (!packageCleanupEntries(package, &currentEntries, error, needsAdministrator)) return false;
    const QSet<QString> roots(currentEntries.begin(), currentEntries.end());
    const OperationLogger log(appDir, QStringLiteral("version"), QFileInfo(package).fileName());
    log.write(QStringLiteral("开始彻底清理"), QStringLiteral("目标：%1\n待删除根项 %2 个：%3")
        .arg(package).arg(roots.size()).arg(currentEntries.join(QStringLiteral("、"))));
    QStringList files;
    QStringList directories;
    QElapsedTimer progressTimer;
    progressTimer.start();
    const auto inspect = [&](const QString &path) {
        const QString relative = QDir(package).relativeFilePath(path);
        const QFileInfo info(path);
        if (!FileOperations::isRelativePath(relative) || FileOperations::isLink(path) ||
            (!info.isDir() && !info.isFile())) {
            *error = QStringLiteral("待清理内容含重定向或无效路径：%1").arg(path);
            return false;
        }
#ifdef Q_OS_WIN
        const QString native = QDir::toNativeSeparators(path);
        const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ | DELETE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            info.isDir() ? FILE_FLAG_BACKUP_SEMANTICS : FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            return removalError(path, GetLastError(), error, needsAdministrator, QStringLiteral("检查文件或目录的删除权限"));
        CloseHandle(handle);
#else
        if (info.isFile() && !FileOperations::canChange(path, error)) return false;
#endif
        if (info.isDir()) directories.append(path);
        else files.append(path);
        if (progressTimer.elapsed() >= 100) {
            reportProgress(progress, QStringLiteral("delete"), QStringLiteral("正在统计：%1 个文件、%2 个目录。")
                .arg(files.size()).arg(directories.size()), 1);
            progressTimer.restart();
        }
        return true;
    };
    for (const QString &root : roots) {
        const QString target = QDir(package).filePath(root);
        if (!QFileInfo::exists(target) && !FileOperations::isLink(target)) continue;
        if (!inspect(target)) return false;
        if (!QFileInfo(target).isDir()) continue;
        QDirIterator iterator(target, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                              QDirIterator::Subdirectories);
        while (iterator.hasNext())
            if (!inspect(iterator.next())) return false;
    }
    QStringList executables;
    for (const QString &file : files)
        if (file.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)) executables.append(QFileInfo(file).fileName());
    const QString running = ProcessLauncher::runningClient(package, executables, error);
    if (!running.isEmpty() || !error->isEmpty()) {
        if (!running.isEmpty()) *error = QStringLiteral("请先关闭当前版本的服务端、客户端及远程登录器：%1").arg(running);
        return false;
    }
    if (!FileOperations::write(cleanupJournal(package), "{\"state\":\"cleaning\"}", error)) {
        return false;
    }
    const qint64 total = files.size() + directories.size();
    qint64 deleted = 0;
    const auto deletedOne = [&] {
        ++deleted;
        if (deleted == total || progressTimer.elapsed() >= 80) {
            reportProgress(progress, QStringLiteral("delete"), QStringLiteral("正在删除旧内容：%1 / %2 项。")
                .arg(deleted).arg(total), 1, deleted, total);
            progressTimer.restart();
        }
    };
    reportProgress(progress, QStringLiteral("delete"), QStringLiteral("正在删除旧内容：0 / %1 项。").arg(total), 1, 0, total);
    for (const QString &file : files) {
        if (!clearRemovalReadOnly(file, error, needsAdministrator)) return false;
#ifdef Q_OS_WIN
        const QString native = QDir::toNativeSeparators(file);
        if (!DeleteFileW(reinterpret_cast<LPCWSTR>(native.utf16())))
            return removalError(file, GetLastError(), error, needsAdministrator, QStringLiteral("删除旧文件"));
#else
        if (!QFile::remove(file)) {
            *error = QStringLiteral("清理文件失败，未开始重新解压：%1").arg(file);
            return false;
        }
#endif
        deletedOne();
    }
    std::sort(directories.begin(), directories.end(), [](const QString &a, const QString &b) { return a.size() > b.size(); });
    for (const QString &directory : directories) {
        // Windows 会拒绝删除带只读属性的空目录，必须在已验证的删除范围内清除该属性。
        if (!clearRemovalReadOnly(directory, error, needsAdministrator)) return false;
#ifdef Q_OS_WIN
        const QString native = QDir::toNativeSeparators(directory);
        if (!RemoveDirectoryW(reinterpret_cast<LPCWSTR>(native.utf16())))
            return removalError(directory, GetLastError(), error, needsAdministrator, QStringLiteral("删除旧目录"));
#else
        if (!QDir().rmdir(directory)) {
            *error = QStringLiteral("清理目录失败，未开始重新解压：%1").arg(directory);
            return false;
        }
#endif
        deletedOne();
    }
    reportProgress(progress, QStringLiteral("delete"), QStringLiteral("已删除 %1 个文件、%2 个目录。")
        .arg(files.size()).arg(directories.size()), 2, total, total);
    reportProgress(progress, QStringLiteral("verify"), QStringLiteral("正在复查是否已全部删除…"), 1);
    QStringList remaining;
    if (!packageCleanupEntries(package, &remaining, error, needsAdministrator)) return false;
    if (!remaining.isEmpty()) {
        *error = QStringLiteral("清理后仍有残留，已停止清理：%1").arg(remaining.join(QStringLiteral("、")));
        return false;
    }
    log.write(QStringLiteral("彻底清理完成"), QStringLiteral("保留名单外残留 0 项；清理结束。"));
    reportProgress(progress, QStringLiteral("verify"), QStringLiteral("删除确认完成：保留名单外残留 0 项，清理结束。"), 2, 1, 1);
    for (const QString &name : {QStringLiteral(".autopy-package-cleanup.json"), QStringLiteral(".autopy-reextract.json")}) {
        const QString state = QDir(package).filePath(name);
        if (QFileInfo::exists(state) && !QFile::remove(state)) {
            *error = QStringLiteral("操作：清除清理状态文件\n文件路径：%1\n原因：文件删除失败。").arg(state);
            return false;
        }
    }
    return true;
}

bool clearWithElevation(const QString &appDir, const QString &package,
                          QString *error, const VersionPackageCleaner::Progress &progress = {})
{
    error->clear();
    bool needsAdministrator = false;
    if (clearLocally(appDir, package, error, &needsAdministrator, progress)) return true;
#ifdef Q_OS_WIN
    if (!needsAdministrator || IsUserAnAdmin()) return false;
    if (QDir::cleanPath(appDir).compare(QCoreApplication::applicationDirPath(), Qt::CaseInsensitive) != 0) {
        *error += QStringLiteral("\n请从对应程序目录运行 AutoPy 后申请管理员权限。");
        return false;
    }
    const OperationLogger log(appDir, QStringLiteral("version"), QFileInfo(package).fileName());
    log.write(QStringLiteral("请求管理员清理权限"), *error);
    reportProgress(progress, QStringLiteral("authorization"), QStringLiteral("权限不足，正在等待 Windows 管理员授权…"), 1);
    QTemporaryDir temporary(QDir::temp().filePath(QStringLiteral("AutoPy-Reextract-XXXXXX")));
    const QString resultPath = temporary.filePath(QStringLiteral("result.json"));
    if (!temporary.isValid() || !FileOperations::write(resultPath, "{}", error)) return false;
    const QString relative = QDir(QDir(appDir).filePath(QStringLiteral("cqbb"))).relativeFilePath(package);
    const QString parameters = QStringLiteral("--cleanup-version-package \"%1\" \"%2\"").arg(relative, resultPath);
    const QString executable = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    request.lpVerb = L"runas";
    request.lpFile = reinterpret_cast<LPCWSTR>(executable.utf16());
    request.lpParameters = reinterpret_cast<LPCWSTR>(parameters.utf16());
    request.nShow = SW_HIDE;
    if (!ShellExecuteExW(&request)) {
        const DWORD code = GetLastError();
        *error = code == ERROR_CANCELLED
            ? QStringLiteral("用户取消了管理员权限授权，已停止清理。")
            : QStringLiteral("无法申请管理员权限（Windows 错误 %1），已停止清理。").arg(code);
        log.write(QStringLiteral("管理员授权未完成"), *error);
        return false;
    }
    if (!request.hProcess) {
        *error = QStringLiteral("未取得管理员清理进程句柄，已停止清理。");
        return false;
    }
    reportProgress(progress, QStringLiteral("authorization"), QStringLiteral("已获得管理员授权，继续清理。"), 2, 1, 1);
    DWORD waited;
    QByteArray lastProgress;
    do {
        waited = WaitForSingleObject(request.hProcess, 100);
        QFile progressFile(temporary.filePath(QStringLiteral("progress.json")));
        if (progress && progressFile.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = progressFile.readAll();
            if (bytes != lastProgress) {
                lastProgress = bytes;
                for (const QJsonValue &value : QJsonDocument::fromJson(bytes).array()) {
                    const QJsonObject item = value.toObject();
                    reportProgress(progress, item.value("phase").toString(), item.value("message").toString(),
                        item.value("status").toInt(), qint64(item.value("completed").toDouble()), qint64(item.value("total").toDouble()));
                }
            }
        }
    } while (waited == WAIT_TIMEOUT);
    DWORD exitCode = 1;
    const bool exited = GetExitCodeProcess(request.hProcess, &exitCode);
    CloseHandle(request.hProcess);
    QByteArray bytes;
    if (waited != WAIT_OBJECT_0 || !exited || !FileOperations::read(resultPath, &bytes, error)) {
        *error = QStringLiteral("未收到管理员清理结果，已停止清理。\n") + *error;
        return false;
    }
    const QJsonObject result = QJsonDocument::fromJson(bytes).object();
    if (exitCode != 0 || result.value(QStringLiteral("schemaVersion")).toInt() != 1 ||
        !result.value(QStringLiteral("elevated")).toBool() || !result.value(QStringLiteral("success")).toBool() ||
        result.value(QStringLiteral("package")).toString().compare(package, Qt::CaseInsensitive) != 0) {
        *error = result.value(QStringLiteral("message")).toString();
        if (error->isEmpty()) *error = QStringLiteral("管理员清理失败或返回结果无效，已停止清理。");
        return false;
    }
    QStringList remaining;
    if (!packageCleanupEntries(package, &remaining, error, &needsAdministrator)) return false;
    if (!remaining.isEmpty()) {
        *error = QStringLiteral("管理员清理后仍存在残留，已停止清理：%1").arg(remaining.join(QStringLiteral("、")));
        return false;
    }
    error->clear();
    log.write(QStringLiteral("管理员清理完成"), QStringLiteral("已复核保留名单外残留 0 项。"));
    return true;
#else
    return false;
#endif
}

}

int VersionPackageCleaner::runHelper(const QStringList &arguments)
{
    if (arguments.value(1) != QStringLiteral("--cleanup-version-package")) return -1;
    if (arguments.size() != 4) return 2;
    const QFileInfo output(arguments.at(3));
    const QFileInfo parent(output.absolutePath());
    // 管理员子进程仅允许向调用方创建的临时结果文件返回结果。
    if (output.fileName() != QStringLiteral("result.json") || !output.isFile() ||
        !parent.fileName().startsWith(QStringLiteral("AutoPy-Reextract-")) ||
        parent.dir().canonicalPath().compare(QDir(QDir::tempPath()).canonicalPath(), Qt::CaseInsensitive) != 0 ||
        FileOperations::isLink(output.absoluteFilePath()) || FileOperations::isLink(parent.absoluteFilePath())) return 2;
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString relative = arguments.at(2);
    QString error;
    bool success = false;
    bool elevated = false;
#ifdef Q_OS_WIN
    elevated = IsUserAnAdmin();
#endif
    const QString package = QDir(QDir(appDir).filePath(QStringLiteral("cqbb"))).filePath(relative);
    if (!elevated) {
        error = QStringLiteral("未获得管理员权限，未执行清理。");
    } else if (!FileOperations::isRelativePath(relative) || relative.contains(QLatin1Char('/'))) {
        error = QStringLiteral("管理员清理目标必须是 cqbb 下的单个版本目录。");
    } else {
        VersionRegistry registry(appDir);
        QJsonArray progressItems;
        const Progress progress = [&](const QString &phase, const QString &message, int status, qint64 completed, qint64 total) {
            const QJsonObject item{{"phase", phase}, {"message", message}, {"status", status},
                                   {"completed", double(completed)}, {"total", double(total)}};
            int index = 0;
            while (index < progressItems.size() && progressItems.at(index).toObject().value("phase").toString() != phase) ++index;
            if (index == progressItems.size()) progressItems.append(item);
            else progressItems.replace(index, item);
            QString ignored;
            FileOperations::write(QDir(parent.absoluteFilePath()).filePath(QStringLiteral("progress.json")),
                                  QJsonDocument(progressItems).toJson(), &ignored);
        };
        if (registry.reload(&error, false)) {
            for (const QVariant &choice : registry.choices()) {
                const VersionInfo *version = registry.find(choice.toMap().value(QStringLiteral("id")).toString());
                if (!version || version->package.compare(package, Qt::CaseInsensitive) != 0) continue;
                bool denied = false;
                success = clearLocally(appDir, package, &error, &denied, progress);
                break;
            }
            if (!success && error.isEmpty()) error = QStringLiteral("管理员清理目标未在版本列表中识别，未执行删除。");
        }
    }
    const QJsonObject result{{"schemaVersion", 1}, {"package", package}, {"elevated", elevated},
                             {"success", success}, {"message", error}};
    QString writeError;
    if (!FileOperations::write(output.absoluteFilePath(), QJsonDocument(result).toJson(), &writeError)) return 2;
    return success ? 0 : 1;
}


QStringList VersionPackageCleaner::preservedFiles()
{
    return {QStringLiteral("path_replacement.json"), QStringLiteral("怪物过滤.txt"), QStringLiteral("物品过滤.txt"),
            QStringLiteral(".autopy-reextract.json"), QStringLiteral(".autopy-package-cleanup.json")};
}

OperationResult VersionPackageCleaner::clear(const QString &package, const Progress &progress) const
{
    QString error;
    const bool success = clearWithElevation(m_appDir, package, &error, progress);
    return {success, success ? QStringLiteral("已清空版本解压内容，保留配置、过滤文件和源压缩包。") : error};
}

bool VersionPackageCleaner::listRemovable(const QString &package, QStringList *entries, QString *error)
{
    bool denied = false;
    return packageCleanupEntries(package, entries, error, &denied);
}

bool VersionPackageCleaner::hasPendingCleanup(const QString &package)
{
    return QFileInfo::exists(cleanupJournal(package));
}
