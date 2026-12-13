#include "VersionClientLauncher.h"
#include "OperationLogger.h"
#include "PatchManager.h"
#include "PatchScanner.h"
#include "ProcessLauncher.h"

#include <QDir>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QThread>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSet>
#include <QStorageInfo>
#include <QTemporaryDir>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shellapi.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shlobj.h>
#include <servprov.h>
#include <wrl/client.h>
#endif

namespace {
const QString marker = QStringLiteral(".autopy-client.json");
const QString clientFolder = QStringLiteral("客户端");
const QString module = QStringLiteral("bluem2_client.dat");

struct Entry {
    QString relative;
    QString source;
    bool directory;
    qint64 size;
};

bool collect(const QDir &directory, const QSet<QString> &excludedDirs,
             QMap<QString, Entry> *entries, QString *error)
{
    const auto filters = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;
    QDirIterator iterator(directory.absolutePath(), filters, QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
        const QString source = iterator.next();
        const QString relative = directory.relativeFilePath(source);
        const QString key = relative.toCaseFolded();
        QString ancestor = key;
        while (!ancestor.isEmpty() && !excludedDirs.contains(ancestor))
            ancestor = ancestor.left(qMax(0, ancestor.lastIndexOf(QLatin1Char('/'))));
        if (!ancestor.isEmpty())
            continue;
        const QFileInfo info = iterator.fileInfo();
        if (!FileOperations::isRelativePath(relative) || FileOperations::isLink(source) ||
            (!info.isDir() && !info.isFile()) || !info.isReadable() || entries->contains(key)) {
            *error = QStringLiteral("客户端来源包含不可读取、冲突或重定向的路径：%1").arg(source);
            return false;
        }
        entries->insert(key, {relative, source, info.isDir(), info.size()});
    }
    return true;
}

bool makePlan(const QString &appDir, const QDir &base, const VersionInfo &version,
              QMap<QString, Entry> *plan, QString *error)
{
    QMap<QString, QString> originals;
    QStringList addedDirs;
    if (!QFileInfo(base.absolutePath()).isDir() || FileOperations::isLink(base.absolutePath())) {
        *error = QStringLiteral("找不到可用的原始客户端：%1").arg(base.absolutePath());
        return false;
    }
    if (!PatchManager(appDir, base.absolutePath()).originalFiles(&originals, &addedDirs, error))
        return false;

    QSet<QString> excluded;
    for (const QString &name : addedDirs)
        excluded.insert(name.toCaseFolded());
    // Retain the source archive in the shared directory without copying gigabytes to every version.
    for (const QString &name : base.entryList({QStringLiteral("*.rar")}, QDir::Files))
        excluded.insert(name.toCaseFolded());
    if (!collect(base, excluded, plan, error))
        return false;
    for (auto it = originals.cbegin(); it != originals.cend(); ++it) {
        const QString key = it.key().toCaseFolded();
        if (it.value().isEmpty())
            plan->remove(key);
        else
            plan->insert(key, {it.key(), it.value(), false, QFileInfo(it.value()).size()});
    }

    bool hasArchives = false;
    bool hasMaps = false;
    for (auto it = plan->cbegin(); it != plan->cend(); ++it) {
        if (it->directory || it->size <= 0)
            continue;
        const QString &key = it.key();
        hasArchives |= key.startsWith(QStringLiteral("data/")) &&
            (key.endsWith(QStringLiteral(".wzl")) || key.endsWith(QStringLiteral(".wil")) ||
             key.endsWith(QStringLiteral(".wis")) || key.endsWith(QStringLiteral(".pak")));
        hasMaps |= key.startsWith(QStringLiteral("map/")) && key.endsWith(QStringLiteral(".map"));
    }
    if (!hasArchives || !hasMaps) {
        *error = QStringLiteral("原始客户端缺少公共素材或地图。请将完整的客户端文件放回此目录后再启动。\n%1")
                     .arg(QDir::toNativeSeparators(base.absolutePath()));
        return false;
    }

    QMap<QString, Entry> patch;
    const QDir patchDir(version.patchDir);
    if (!patchDir.exists() || !PatchScanner::safeTarget(version.package,
            QDir(version.package).relativeFilePath(patchDir.absolutePath()), error)) {
        if (error->isEmpty())
            *error = QStringLiteral("找不到所选版本的补丁目录：%1").arg(version.patchDir);
        return false;
    }
    if (!collect(patchDir, {}, &patch, error))
        return false;
    for (const QString &required : {version.clientExe, module}) {
        const auto entry = patch.constFind(required.toCaseFolded());
        if (entry == patch.cend() || entry->directory) {
            *error = QStringLiteral("所选版本的补丁缺少配套文件：%1\n%2").arg(required, version.patchDir);
            return false;
        }
    }

    for (auto it = plan->begin(); it != plan->end();) {
        const QString key = it.key();
        if (key == marker || (!it->directory && !key.contains(QLatin1Char('/')) &&
            key.endsWith(QStringLiteral(".exe")) && !patch.contains(key)))
            it = plan->erase(it);
        else
            ++it;
    }
    for (auto it = patch.cbegin(); it != patch.cend(); ++it) {
        const auto previous = plan->constFind(it.key());
        if (it.key() == marker || (previous != plan->cend() && previous->directory != it->directory)) {
            *error = QStringLiteral("补丁与客户端路径冲突：%1").arg(it->relative);
            return false;
        }
        Entry entry = it.value();
        if (previous != plan->cend())
            entry.relative = previous->relative;
        plan->insert(it.key(), entry);
    }
    // Preserve the spelling of each resolved parent directory in the merged tree.
    for (auto it = plan->begin(); it != plan->end(); ++it) {
        const int slash = it.key().lastIndexOf(QLatin1Char('/'));
        if (slash < 0)
            continue;
        const auto parent = plan->constFind(it.key().left(slash));
        if (parent == plan->cend() || !parent->directory) {
            *error = QStringLiteral("补丁目录与客户端文件冲突：%1").arg(it->relative);
            return false;
        }
        it->relative = parent->relative + QLatin1Char('/') + QFileInfo(it->relative).fileName();
    }
    return true;
}

QString spaceError(const QStorageInfo &disk, qint64 required)
{
    constexpr qint64 mib = 1024 * 1024;
    return QStringLiteral("磁盘空间不足，无法生成客户端。\n%1\n需要约 %2 MiB，可用约 %3 MiB。")
        .arg(QDir::toNativeSeparators(disk.rootPath())).arg((required + mib - 1) / mib)
        .arg(qMax<qint64>(0, disk.bytesAvailable()) / mib);
}

bool generate(const QString &appDir, const QDir &base, const VersionInfo &version,
              const QString &target, const OperationLogger &log, QString *error)
{
    const QString data = QDir(QFileInfo(base.absolutePath()).absolutePath()).filePath(QStringLiteral("PatchData"));
    if (!PatchScanner::safeTarget(data, QStringLiteral("patch.lock"), error) || !QDir().mkpath(data)) {
        if (error->isEmpty())
            *error = QStringLiteral("无法打开原始客户端的补丁状态目录：%1").arg(data);
        return false;
    }
    QLockFile sourceLock(QDir(data).filePath(QStringLiteral("patch.lock")));
    sourceLock.setStaleLockTime(0);
    if (!sourceLock.tryLock(0)) {
        *error = QStringLiteral("原始客户端正在进行补丁操作，请稍后重试。");
        return false;
    }

    QMap<QString, Entry> plan;
    if (!makePlan(appDir, base, version, &plan, error))
        return false;
    const QStorageInfo disk(version.package);
    if (!disk.isValid() || !disk.isReady() || disk.isReadOnly() || disk.bytesAvailable() < 0) {
        *error = QStringLiteral("无法获取目标磁盘的可用空间：%1").arg(version.package);
        return false;
    }
    const qint64 blockSize = qMax<qint64>(4096, disk.blockSize());
    qint64 required = 4 * 1024 * 1024;
    for (const Entry &entry : plan)
        required += qMax(blockSize, ((entry.size + blockSize - 1) / blockSize) * blockSize);
    if (required > disk.bytesAvailable()) {
        *error = spaceError(disk, required);
        return false;
    }
    log.write(QStringLiteral("开始生成"), QStringLiteral("%1\n%2 个目录和文件，预计占用 %3 MiB。")
        .arg(QDir::toNativeSeparators(target)).arg(plan.size()).arg(required / (1024 * 1024)));

    QDir package(version.package);
    QTemporaryDir stage(package.filePath(QStringLiteral(".autopy-client-XXXXXX")));
    if (!stage.isValid()) {
        *error = QStringLiteral("无法创建客户端暂存目录：%1").arg(stage.errorString());
        return false;
    }
    const QDir destination(stage.path());
    for (const Entry &entry : plan) {
        const QString output = destination.filePath(entry.relative);
        if (entry.directory) {
            if (destination.mkpath(entry.relative))
                continue;
            *error = QStringLiteral("无法创建客户端目录：%1").arg(output);
            return false;
        }
#ifdef Q_OS_WIN
        const QString from = QDir::toNativeSeparators(entry.source);
        const QString to = QDir::toNativeSeparators(output);
        if (CopyFileW(reinterpret_cast<LPCWSTR>(from.utf16()), reinterpret_cast<LPCWSTR>(to.utf16()), TRUE))
            continue;
        const DWORD code = GetLastError();
        if (code == ERROR_DISK_FULL || code == ERROR_HANDLE_DISK_FULL)
            *error = spaceError(QStorageInfo(version.package), entry.size);
        else
            *error = QStringLiteral("复制客户端文件失败（Windows 错误 %1）。\n%2").arg(code).arg(entry.source);
#else
        QFile file(entry.source);
        if (file.copy(output))
            continue;
        *error = QStringLiteral("复制客户端文件失败：%1\n%2").arg(entry.source, file.errorString());
#endif
        return false;
    }
    const QJsonObject record{{QStringLiteral("schemaVersion"), 1},
                             {QStringLiteral("versionId"), version.id},
                             {QStringLiteral("launcher"), version.clientExe}};
    if (!FileOperations::write(destination.filePath(marker), QJsonDocument(record).toJson(), error))
        return false;
    if (!package.rename(QFileInfo(stage.path()).fileName(), clientFolder)) {
        *error = QStringLiteral("无法保存生成的客户端。请检查目标目录是否被占用。\n%1").arg(target);
        return false;
    }
    stage.setAutoRemove(false);
    log.write(QStringLiteral("生成完成"), QDir::toNativeSeparators(target));
    return true;
}

OperationResult launch(const QString &exe, const QString &path)
{
#ifdef Q_OS_WIN
    using Microsoft::WRL::ComPtr;
    const QString program = QDir::toNativeSeparators(exe);
    const QString workingDir = QDir::toNativeSeparators(path);
    const auto failure = [&](const QString &stage, HRESULT code) -> OperationResult {
        return {false, QStringLiteral("登录器启动失败：%1（0x%2）。\n%3")
            .arg(stage, QString::number(quint32(code), 16).rightJustified(8, QLatin1Char('0')), program)};
    };
    DWORD binaryType = 0;
    if (!GetBinaryTypeW(reinterpret_cast<LPCWSTR>(program.utf16()), &binaryType))
        return failure(QStringLiteral("程序文件不可执行"), HRESULT_FROM_WIN32(GetLastError()));

    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(initialized))
        return failure(QStringLiteral("无法初始化桌面启动组件"), initialized);
    const auto apartment = qScopeGuard([] { CoUninitialize(); });

    // 从桌面取得自动化对象，让启动上下文与资源管理器双击一致。
    ComPtr<IShellWindows> windows;
    HRESULT code = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                                     IID_PPV_ARGS(windows.GetAddressOf()));
    if (FAILED(code))
        return failure(QStringLiteral("无法连接资源管理器"), code);
    VARIANT empty{};
    long desktopWindow = 0;
    ComPtr<IDispatch> desktop;
    code = windows->FindWindowSW(&empty, &empty, SWC_DESKTOP, &desktopWindow,
                                 SWFO_NEEDDISPATCH, desktop.GetAddressOf());
    if (code != S_OK || !desktop)
        return failure(QStringLiteral("无法取得当前桌面"), code == S_OK ? E_FAIL : code);
    ComPtr<IServiceProvider> services;
    code = desktop.As(&services);
    if (FAILED(code))
        return failure(QStringLiteral("无法访问桌面服务"), code);
    ComPtr<IShellBrowser> browser;
    code = services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(browser.GetAddressOf()));
    if (FAILED(code))
        return failure(QStringLiteral("无法取得桌面浏览器"), code);
    ComPtr<IShellView> view;
    code = browser->QueryActiveShellView(view.GetAddressOf());
    if (FAILED(code))
        return failure(QStringLiteral("无法取得桌面视图"), code);
    ComPtr<IDispatch> background;
    code = view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(background.GetAddressOf()));
    if (FAILED(code))
        return failure(QStringLiteral("无法取得桌面启动对象"), code);
    ComPtr<IShellFolderViewDual> folder;
    code = background.As(&folder);
    if (FAILED(code))
        return failure(QStringLiteral("无法访问桌面文件夹"), code);
    ComPtr<IDispatch> application;
    code = folder->get_Application(application.GetAddressOf());
    if (FAILED(code))
        return failure(QStringLiteral("无法取得桌面应用"), code);
    ComPtr<IShellDispatch2> shell;
    code = application.As(&shell);
    if (FAILED(code))
        return failure(QStringLiteral("无法访问桌面启动接口"), code);

    BSTR file = SysAllocString(reinterpret_cast<LPCWSTR>(program.utf16()));
    VARIANT directory{};
    directory.vt = VT_BSTR;
    directory.bstrVal = SysAllocString(reinterpret_cast<LPCWSTR>(workingDir.utf16()));
    VARIANT operation{};
    operation.vt = VT_BSTR;
    operation.bstrVal = SysAllocString(L"open");
    const auto arguments = qScopeGuard([&] {
        SysFreeString(file);
        VariantClear(&directory);
        VariantClear(&operation);
    });
    if (!file || !directory.bstrVal || !operation.bstrVal)
        return failure(QStringLiteral("无法分配启动参数"), E_OUTOFMEMORY);
    VARIANT show{};
    show.vt = VT_I4;
    show.lVal = SW_SHOWNORMAL;
    code = shell->ShellExecute(file, empty, directory, operation, show);
    if (FAILED(code))
        return failure(QStringLiteral("资源管理器未能启动程序"), code);

    // 桌面接口不返回进程句柄，仍按所选版本目录确认程序实际存活。
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 5000) {
        QString error;
        qint64 processId = 0;
        const QString running = ProcessLauncher::runningClient(path, {QFileInfo(exe).fileName()}, &error, &processId);
        if (!error.isEmpty())
            return {false, error};
        if (QDir::cleanPath(running).compare(QDir::cleanPath(exe), Qt::CaseInsensitive) == 0) {
            const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                                                FALSE, DWORD(processId));
            if (!process)
                return failure(QStringLiteral("无法确认登录器进程"), HRESULT_FROM_WIN32(GetLastError()));
            const auto handle = qScopeGuard([process] { CloseHandle(process); });
            wchar_t image[32768];
            DWORD length = 32768;
            if (!QueryFullProcessImageNameW(process, 0, image, &length))
                return failure(QStringLiteral("无法确认登录器路径"), HRESULT_FROM_WIN32(GetLastError()));
            if (QString::fromWCharArray(image, int(length)).compare(program, Qt::CaseInsensitive) != 0)
                return {false, QStringLiteral("登录器进程路径已变化。\n%1").arg(program)};
            const DWORD wait = WaitForSingleObject(process, 1500);
            if (wait == WAIT_TIMEOUT)
                return {true, QStringLiteral("登录器已启动（PID %1）。\n%2").arg(processId).arg(program)};
            if (wait == WAIT_FAILED)
                return failure(QStringLiteral("无法确认登录器状态"), HRESULT_FROM_WIN32(GetLastError()));
            DWORD exitCode = 0;
            if (!GetExitCodeProcess(process, &exitCode))
                return failure(QStringLiteral("无法读取登录器退出码"), HRESULT_FROM_WIN32(GetLastError()));
            return {false, QStringLiteral("登录器已退出（退出码 %1）。\n%2").arg(exitCode).arg(program)};
        }
        QThread::msleep(50);
    }
    return {false, QStringLiteral("等待登录器启动超时。\n%1").arg(program)};
#else
    Q_UNUSED(exe)
    Q_UNUSED(path)
    return {false, QStringLiteral("版本启动需要 Windows。")};
#endif
}
}

QString VersionClientLauncher::directory(const VersionInfo &version)
{
    return QDir(version.package).filePath(clientFolder);
}

OperationResult VersionClientLauncher::start(const QString &appDir, const QString &clientDir,
                                             const VersionInfo &version)
{
    const QDir collection(QFileInfo(clientDir).absolutePath());
    const QString package = collection.relativeFilePath(version.package);
    const QDir destination(directory(version));
    const QString path = destination.absolutePath();
    QString error;
    if (!FileOperations::isRelativePath(version.clientExe) ||
        !version.clientExe.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive))
        return {false, QStringLiteral("所选版本缺少明确的配套登录器。\n%1").arg(version.patchDir)};
    if (!QFileInfo(version.package).isDir() || !PatchScanner::safeTarget(collection.absolutePath(),
            package + QStringLiteral("/.autopy-client.lock"), &error) ||
        !PatchScanner::safeTarget(version.package, clientFolder, &error))
        return {false, QStringLiteral("无法使用版本目录：%1\n%2").arg(version.package, error)};
    QLockFile lock(QDir(version.package).filePath(QStringLiteral(".autopy-client.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0))
        return {false, QStringLiteral("该版本的客户端正在生成或启动，请稍后重试。\n%1").arg(path)};

    const OperationLogger log(appDir, QStringLiteral("version_client"), version.name);
    if (!QFileInfo::exists(path)) {
        if (!generate(appDir, QDir(clientDir), version, path, log, &error))
            return {false, error};
    } else {
        QByteArray bytes;
        if (!destination.exists() || !PatchScanner::safeTarget(path, marker, &error) ||
            !FileOperations::read(destination.filePath(marker), &bytes, &error))
            return {false, QStringLiteral("目标目录已存在，无法确认它是此版本生成的客户端。\n%1").arg(path)};
        const QJsonObject info = QJsonDocument::fromJson(bytes).object();
        if (info.value(QStringLiteral("schemaVersion")).toInt() != 1 ||
            info.value(QStringLiteral("versionId")).toString() != version.id ||
            info.value(QStringLiteral("launcher")).toString() != version.clientExe)
            return {false, QStringLiteral("已有客户端与所选版本的配置不匹配。\n%1").arg(path)};
        log.write(QStringLiteral("复用客户端"), QDir::toNativeSeparators(path));
    }
    for (const QString &relative : {version.clientExe, module}) {
        if (!PatchScanner::safeTarget(path, relative, &error) || !QFileInfo(destination.filePath(relative)).isFile())
            return {false, QStringLiteral("生成的客户端缺少可用文件：%1\n%2").arg(destination.filePath(relative), error)};
    }
    const QString exe = destination.filePath(version.clientExe);
    const QString running = ProcessLauncher::runningClient(path, {QFileInfo(exe).fileName(), module}, &error);
    if (!running.isEmpty())
        return {false, QStringLiteral("该版本客户端已在运行。\n%1").arg(QDir::toNativeSeparators(running))};
    if (!error.isEmpty())
        return {false, error};
    return launch(exe, path);
}
