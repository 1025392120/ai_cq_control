#include "ClientLauncher.h"
#include "FileOperations.h"
#include "PatchManager.h"
#include "PathReplacement.h"
#include "VersionRegistry.h"
#include "VersionClientLauncher.h"
#include "gamecontroller.h"

#include <QDir>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSettings>
#include <QSignalSpy>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QTest>
#include <QTextCodec>
#include <QTimer>
#include <cstdlib>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <winioctl.h>
#endif

namespace {
int failures = 0;

bool check(bool success, const QString &label, const QString &detail = {})
{
    qInfo().noquote() << (success ? "PASS" : "FAIL") << label;
    if (!success) {
        ++failures;
        qWarning().noquote() << detail;
    }
    return success;
}

void put(const QString &path, const QByteArray &bytes)
{
    QString error;
    if (!FileOperations::write(path, bytes, &error))
        qFatal("%s", qPrintable(error));
}

QByteArray get(const QString &path)
{
    QString error;
    QByteArray bytes;
    if (!FileOperations::read(path, &bytes, &error))
        qFatal("%s", qPrintable(error));
    return bytes;
}

struct Fixture {
    QDir root;
    VersionRegistry registry;
    QString client;
    QString server;
    QString patch;
    QString remote;

    explicit Fixture(const QString &path)
        : root(path), registry(path), client(registry.clientDir()),
          server(QDir(registry.collectionDir()).filePath(QStringLiteral("第三套 [BLUE]/服务端/MirServer"))),
          patch(QDir(registry.collectionDir()).filePath(QStringLiteral("第三套 [BLUE]/补丁"))),
          remote(QDir(registry.collectionDir()).filePath(QStringLiteral("第三套 [BLUE]/登录器/配置器.exe")))
    {
    }

    void setup()
    {
        QJsonObject config = QJsonDocument::fromJson(get(QStringLiteral(":/config/combined_versions.json"))).object();
        QJsonArray items = config.value(QStringLiteral("versions")).toArray();
        items.append(QJsonObject{{"id", "third"}, {"name", QStringLiteral("第三套")},
                                 {"packageDir", QStringLiteral("第三套 [BLUE]")},
                                 {"serverDir", QStringLiteral("服务端/MirServer")}, {"serverExe", "GameCenter.exe"},
                                 {"patchDir", QStringLiteral("补丁")}, {"remoteLauncher", QStringLiteral("登录器/配置器.exe")},
                                 {"clientExe", QStringLiteral("客户端.exe")}, {"enabled", true},
                                 {"legacyServerRoots", QJsonArray{QStringLiteral("D:/MirServer-璀璨合击00207-04")}}});
        config.insert(QStringLiteral("versions"), items);
        put(registry.configPath(), QJsonDocument(config).toJson());
        put(QDir(server).filePath(QStringLiteral("GameCenter.exe")), "fixture");
        put(remote, "fixture");
        put(QDir(client).filePath(QStringLiteral("Data/A.txt")), "original");
        put(QDir(client).filePath(QStringLiteral("unrelated.keep")), "do not change");
        put(QDir(patch).filePath(QStringLiteral("data/a.txt")), "patched");
        put(QDir(patch).filePath(QStringLiteral("new/b.txt")), "new patch file");
        put(QDir(patch).filePath(QStringLiteral("客户端.exe")), "not an executable");
    }
};

const PatchManager::Progress ignore = [](int, int, const QString &) {};

void launcherLifecycle()
{
    QTemporaryDir temp(QDir::temp().filePath(QStringLiteral("AutoPy 启停 [测试]-XXXXXX")));
    const QDir root(temp.path());
    const QString remote = root.filePath(QStringLiteral("remote/AutoPyProcessFixture.exe"));
    const QString client = root.filePath(QStringLiteral("client/AutoPyProcessFixture.exe"));
    const QString other = root.filePath(QStringLiteral("other/AutoPyProcessFixture.exe"));
    for (const QString &exe : {remote, client, other}) {
        QDir().mkpath(QFileInfo(exe).absolutePath());
        if (!check(QFile::copy(QCoreApplication::applicationFilePath(), exe), QStringLiteral("copy lifecycle fixture")))
            return;
    }
    ProcessLauncher process;
    RemoteLauncherManager manager(process);
    auto run = [&](const std::function<void(std::function<void(const OperationResult &)>)> &action) {
        QEventLoop loop;
        OperationResult result{false, QStringLiteral("test timeout")};
        bool completed = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        action([&](const OperationResult &value) { result = value; completed = true; loop.quit(); });
        if (!completed) {
            timer.start(50000);
            loop.exec();
        }
        return result;
    };
    QProcess remoteProcess, clientProcess, otherProcess;
    remoteProcess.start(remote, QStringList{});
    clientProcess.start(client, QStringList{});
    otherProcess.start(other, QStringList{});
    check(remoteProcess.waitForStarted() && clientProcess.waitForStarted() && otherProcess.waitForStarted(),
          QStringLiteral("start same-name fixtures in three directories"));
    QTest::qWait(800);
    const auto reuse = run([&](auto done) { manager.start(remote, done); });
    check(reuse.success && reuse.message.contains(QStringLiteral("已经启动")) &&
              remoteProcess.state() == QProcess::Running,
          QStringLiteral("reuse existing remote without restarting it"), reuse.message);
    const auto closedClient = run([&](auto done) { manager.stop(QFileInfo(client).absolutePath(), true, done); });
    clientProcess.waitForFinished(1000);
    check(closedClient.success && clientProcess.state() == QProcess::NotRunning &&
              remoteProcess.state() == QProcess::Running && otherProcess.state() == QProcess::Running,
          QStringLiteral("close only the selected client directory"), closedClient.message);
    const auto closedRemote = run([&](auto done) { manager.stop(remote, false, done); });
    remoteProcess.waitForFinished(1000);
    check(closedRemote.success && remoteProcess.state() == QProcess::NotRunning && otherProcess.state() == QProcess::Running,
          QStringLiteral("close exact remote path and preserve other version"), closedRemote.message);
    const auto started = run([&](auto done) { manager.start(remote, done); });
    check(started.success, QStringLiteral("start absent remote"), started.message);
    const auto repeated = run([&](auto done) { manager.start(remote, done); });
    check(repeated.success && repeated.message.contains(QStringLiteral("已经启动")),
          QStringLiteral("repeat start reuses newly started remote"), repeated.message);
    check(run([&](auto done) { manager.stop(remote, false, done); }).success,
          QStringLiteral("cleanup started remote"));
    check(run([&](auto done) { manager.stop(remote, false, done); }).success,
          QStringLiteral("repeat close succeeds when already stopped"));
    const auto missing = run([&](auto done) { manager.start(root.filePath(QStringLiteral("missing.exe")), done); });
    check(!missing.success, QStringLiteral("missing remote reports failure"));
    otherProcess.kill();
    otherProcess.waitForFinished();
}

void versionClients()
{
    QTemporaryDir temp(QDir::temp().filePath(QStringLiteral("AutoPy 版本客户端 [测试]-XXXXXX")));
    if (!check(temp.isValid(), QStringLiteral("client generation fixture")))
        return;
    Fixture f(temp.path());
    f.setup();
    const QDir client(f.client);
    const QDir patchA(f.patch);
    const QDir added(QDir(f.registry.collectionDir()).filePath(QStringLiteral("青云合击单机")));
    const QDir patchB(added.filePath(QStringLiteral("青云合击补丁")));
    put(patchA.filePath(QStringLiteral("bluem2_client.dat")), "module A");
    put(patchB.filePath(QStringLiteral("bluem2_client.dat")), "module B");
    put(patchB.filePath(QStringLiteral("青云合击.exe")), "fixture launcher");
    put(added.filePath(QStringLiteral("青云服务端/MirServer/GameCenter.exe")), "fixture");
    put(added.filePath(QStringLiteral("PSERVER/登录器远程配置服务器.exe")), "fixture");
    put(client.filePath(QStringLiteral("Data/Public.txt")), "pristine shared source");
    put(client.filePath(QStringLiteral("Data/Prguse.wzl")), "public image archive");
    put(client.filePath(QStringLiteral("Map/0.map")), "public map");
    put(client.filePath(QStringLiteral("客户端_原始.rar")), "retained source archive");
    QString error;
    if (!check(f.registry.reload(&error), QStringLiteral("load configured and discovered versions"), error))
        return;
    const VersionInfo *first = f.registry.find(QStringLiteral("third"));
    const VersionInfo *second = nullptr;
    for (const QVariant &choice : f.registry.choices()) {
        const auto row = choice.toMap();
        if (row.value(QStringLiteral("name")).toString() == QStringLiteral("青云合击"))
            second = f.registry.find(row.value(QStringLiteral("id")).toString());
    }
    if (!check(first && second, QStringLiteral("discover unconfigured package and launcher")))
        return;
    const QDir versionA(VersionClientLauncher::directory(*first));
    const QDir versionB(VersionClientLauncher::directory(*second));
    check(!versionA.exists() && !versionB.exists(), QStringLiteral("no directories before first launch"));
    const QString empty = QDir(f.registry.collectionDir()).filePath(QStringLiteral("空客户端"));
    if (check(QDir().mkpath(empty), QStringLiteral("make empty shared client fixture"))) {
        const auto incomplete = VersionClientLauncher::start(f.root.absolutePath(), empty, *second);
        check(!incomplete.success && !versionB.exists() &&
                  incomplete.message.contains(QStringLiteral("原始客户端缺少公共素材或地图")),
              QStringLiteral("reject a patch-only client before it is generated"), incomplete.message);
    }
    const PatchManager legacy(f.root.absolutePath(), f.client);
    const auto installed = legacy.install(*first, ignore);
    if (!check(installed.success, QStringLiteral("prepare old installed patch A"), installed.message))
        return;

    const auto generateB = VersionClientLauncher::start(f.root.absolutePath(), f.client, *second);
    if (!check(versionB.exists() && !versionA.exists(), QStringLiteral("first launch only generates selected B"),
               generateB.message))
        return;
    check(get(versionB.filePath(QStringLiteral("bluem2_client.dat"))) == "module B" &&
              get(versionB.filePath(QStringLiteral("Data/A.txt"))) == "original" &&
              !versionB.exists(QStringLiteral("new/b.txt")),
          QStringLiteral("B gets its own patch and clean fallback from the original"));
    check(!versionB.exists(QStringLiteral("客户端_原始.rar")) &&
              client.exists(QStringLiteral("客户端_原始.rar")),
          QStringLiteral("retain original RAR without duplicating it in independent clients"));
    put(versionB.filePath(QStringLiteral("Data/Public.txt")), "B runtime settings");
    put(patchB.filePath(QStringLiteral("bluem2_client.dat")), "changed source module");
    VersionClientLauncher::start(f.root.absolutePath(), f.client, *second);
    check(get(versionB.filePath(QStringLiteral("Data/Public.txt"))) == "B runtime settings" &&
              get(versionB.filePath(QStringLiteral("bluem2_client.dat"))) == "module B" &&
              get(client.filePath(QStringLiteral("Data/Public.txt"))) == "pristine shared source",
          QStringLiteral("reuse retains local settings and a private copy of the shared files"));

#ifdef Q_OS_WIN
    const QString huge = QDir::toNativeSeparators(patchA.filePath(QStringLiteral("too-large.bin")));
    const HANDLE sparse = CreateFileW(reinterpret_cast<LPCWSTR>(huge.utf16()), GENERIC_WRITE, 0,
        nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (check(sparse != INVALID_HANDLE_VALUE, QStringLiteral("create generation disk-space fixture"))) {
        LARGE_INTEGER size{};
        size.QuadPart = QStorageInfo(first->package).bytesAvailable() + 16 * 1024 * 1024;
        DWORD ignored = 0;
        const bool sized = DeviceIoControl(sparse, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &ignored, nullptr) &&
            SetFilePointerEx(sparse, size, nullptr, FILE_BEGIN) && SetEndOfFile(sparse);
        CloseHandle(sparse);
        if (check(sized, QStringLiteral("size fixture beyond available space"))) {
            const auto limited = VersionClientLauncher::start(f.root.absolutePath(), f.client, *first);
            check(!limited.success && limited.message.contains(QStringLiteral("磁盘空间不足")) && !versionA.exists(),
                  QStringLiteral("insufficient space is reported before committing a directory"), limited.message);
        }
        QFile::remove(huge);
    }
#endif
    const auto generateA = VersionClientLauncher::start(f.root.absolutePath(), f.client, *first);
    if (check(versionA.exists(), QStringLiteral("generate and keep a separate A on first use"), generateA.message)) {
        check(get(versionA.filePath(QStringLiteral("Data/A.txt"))) == "patched" &&
                  get(versionA.filePath(QStringLiteral("bluem2_client.dat"))) == "module A" &&
                  get(versionB.filePath(QStringLiteral("bluem2_client.dat"))) == "module B" &&
                  legacy.status().id == first->id,
              QStringLiteral("each version stays separate and legacy state is preserved"));
    }
}

void synthetic()
{
    QTemporaryDir temp(QDir::temp().filePath(QStringLiteral("AutoPy 测试 [事务]-XXXXXX")));
    if (!check(temp.isValid(), QStringLiteral("isolated fixture")))
        return;
    Fixture f(temp.path());
    f.setup();
    QString error;
    if (!check(f.registry.reload(&error), QStringLiteral("load dynamic version configuration"), error))
        return;
    const auto *version = f.registry.find(QStringLiteral("third"));
    if (!check(version && !f.registry.find(QStringLiteral("cuican")) &&
                   f.registry.choices().size() == 4,
               QStringLiteral("discover third version, disable missing packages")))
        return;

    const QByteArray savedConfig = get(f.registry.configPath());
    QJsonObject editing = QJsonDocument::fromJson(savedConfig).object();
    QJsonArray items = editing.value(QStringLiteral("versions")).toArray();
    QJsonObject third = items.last().toObject();
    third.insert(QStringLiteral("serverExe"), QStringLiteral("alternate.exe"));
    items.replace(items.size() - 1, third);
    editing.insert(QStringLiteral("versions"), items);
    put(f.registry.configPath(), QJsonDocument(editing).toJson());
    check(f.registry.reload(&error) && f.registry.find(QStringLiteral("third")) &&
              f.registry.find(QStringLiteral("third"))->serverExe.endsWith(QStringLiteral("/alternate.exe")),
          QStringLiteral("refresh activates an edited server path"), error);
    if (const auto *edited = f.registry.find(QStringLiteral("third"))) {
        ProcessLauncher launcher;
        ServerManager(launcher).run(edited->serverExe, true, [](const OperationResult &result) {
            check(!result.success && result.message.contains(QStringLiteral("alternate.exe")),
                  QStringLiteral("missing service executable reports the configured path"));
        });
    }
    put(f.registry.configPath(), savedConfig);
    QFile::rename(f.remote, f.remote + QStringLiteral(".moved"));
    check(f.registry.reload(&error) && f.registry.find(QStringLiteral("third")) &&
              !f.registry.find(QStringLiteral("third"))->issues.isEmpty(),
          QStringLiteral("missing remote launcher marks incomplete while server stays selectable"));
    version = f.registry.find(QStringLiteral("third"));
    if (!version)
        return;
    ProcessLauncher launcher;
    RemoteLauncherManager(launcher).start(version->remoteLauncher, [](const OperationResult &result) {
        check(!result.success && result.message.contains(QStringLiteral("配置器.exe")),
              QStringLiteral("missing remote launcher reports the configured path"));
    });
#ifdef Q_OS_WIN
    QEventLoop workingDirectoryCheck;
    launcher.runCommand(QStringLiteral("Write-Output $workingDirectory"), f.client, 10000,
                         [&](const ProcessLauncher::Result &result) {
        check(result.normalExit && result.exitCode == 0 &&
                  QString::fromUtf8(result.output) == QDir::toNativeSeparators(f.client),
              QStringLiteral("PowerShell receives the literal shared client working directory"),
              QString::fromUtf8(result.diagnostics));
        workingDirectoryCheck.quit();
    }, version->clientExe);
    workingDirectoryCheck.exec();
#endif

    const QDir server(f.server);
    const auto *gb = QTextCodec::codecForName("GB18030");
    const QByteArray input = gb->fromUnicode(QStringLiteral("路径=D:\\MirServer-璀璨合击00207-04\\数据\r\n另一个=d:/MirServer/map\r\n旁边=D:\\MirServer-Other\\keep\r\n"));
    const QString config = server.filePath(QStringLiteral("Config.ini"));
    put(config, input);
    const QString setup = server.filePath(QStringLiteral("Setup.ini"));
    const QString db = server.filePath(QStringLiteral("DBServer/dbsrc.ini"));
    const QString mir = server.filePath(QStringLiteral("Mir200/!Setup.txt"));
    const QByteArray excludedInput("Path=D:\\MirServer\\MustStay\r\n");
    QStringList excludedFiles{
        server.filePath(QStringLiteral("Other.ini")),
        server.filePath(QStringLiteral("Mir200/Setup.ini")),
        server.filePath(QStringLiteral("DBServer/dbsrc.ini.bak"))
    };
    const QDir otherServer(f.root.filePath(QStringLiteral("另一版本/MirServer")));
    for (const QString &name : {QStringLiteral("Setup.ini"), QStringLiteral("Config.ini"),
                                QStringLiteral("DBServer/dbsrc.ini"), QStringLiteral("Mir200/!Setup.txt")})
        excludedFiles << otherServer.filePath(name);
    for (const QString &file : excludedFiles)
        put(file, excludedInput);
    put(setup, QByteArray::fromHex("efbbbf") + QStringLiteral("路径=D:\\MirServer\\地图\r\n").toUtf8());
    put(db, "DB=D:\\MirServer\\DBServer\r\n");
    auto replaced = PathReplacement::run(f.root.absolutePath(), *version);
    check(!replaced.operation.success && get(config) == input && replaced.report.contains(QStringLiteral("替换前")),
          QStringLiteral("path preflight reports changes without writing if a file is missing"), replaced.report);
    put(mir, "TEST=D:\\MirServer\\Mir200\r\n");
#ifdef Q_OS_WIN
    const QString nativeMir = QDir::toNativeSeparators(mir);
    const HANDLE lockedConfig = CreateFileW(reinterpret_cast<LPCWSTR>(nativeMir.utf16()), GENERIC_READ,
                                           FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(lockedConfig != INVALID_HANDLE_VALUE, QStringLiteral("lock configuration file for rollback test"));
    if (lockedConfig != INVALID_HANDLE_VALUE) {
        replaced = PathReplacement::run(f.root.absolutePath(), *version);
        check(!replaced.operation.success && get(config) == input &&
                  replaced.operation.message.contains(QStringLiteral("已回滚")),
              QStringLiteral("path transaction rolls back earlier files when later file is locked"), replaced.report);
        CloseHandle(lockedConfig);
    }
#endif
    replaced = PathReplacement::run(f.root.absolutePath(), *version);
    const QString native = QDir::toNativeSeparators(f.server);
    const QByteArray expected = gb->fromUnicode(QStringLiteral("路径=%1\\数据\r\n另一个=%1/map\r\n旁边=%1\\keep\r\n").arg(native));
    check(replaced.operation.success && get(config) == expected &&
              get(setup).startsWith(QByteArray::fromHex("efbbbf")) &&
              replaced.report.contains(QStringLiteral("结果  成功")),
          QStringLiteral("all literal old-root occurrences, suffixes, encoding, BOM, CRLF and report"), replaced.report);
    bool otherFilesPreserved = true;
    for (const QString &file : excludedFiles)
        otherFilesPreserved &= get(file) == excludedInput;
    check(otherFilesPreserved, QStringLiteral("path replacement preserves other files and other versions"));
    check(replaced.report.contains(QStringLiteral("实际写入 4 个文件")) &&
              replaced.report.contains(QStringLiteral("6 处路径")),
          QStringLiteral("report distinguishes target files from changed path entries"), replaced.report);
    check(PathReplacement::run(f.root.absolutePath(), *version).operation.message.contains(QStringLiteral("未发现")),
          QStringLiteral("path replacement is idempotent"));

    check(PathReplacement::inspect(*version).status == 1,
          QStringLiteral("inspection reports all four files as current"));
    const QString oldRoot = QStringLiteral("E:\\旧位置 [测试]\\AutoPy\\合击集合版本\\情怀合击单机\\情怀服务端\\Mirserver");
    for (const QString &relative : PathReplacement::targetFiles())
        put(server.filePath(relative), gb->fromUnicode(QStringLiteral("Path=%1\\Data\\\r\nKeep=C:\\Windows\\\r\n").arg(oldRoot)));
    const auto inspection = PathReplacement::inspect(*version);
    check(inspection.status == 2 && inspection.paths.contains(oldRoot),
          QStringLiteral("inspection detects moved application root with Chinese and spaces"));
    replaced = PathReplacement::run(f.root.absolutePath(), *version);
    bool movedCorrectly = replaced.operation.success;
    for (const QString &relative : PathReplacement::targetFiles())
        movedCorrectly &= get(server.filePath(relative)) == gb->fromUnicode(
            QStringLiteral("Path=%1\\Data\\\r\nKeep=C:\\Windows\\\r\n").arg(native));
    check(movedCorrectly && PathReplacement::inspect(*version).status == 1,
          QStringLiteral("moving application replaces the complete root in all four files and refreshes status"), replaced.report);
    put(db, "NoPath=1\r\n");
    check(PathReplacement::inspect(*version).status == 3,
          QStringLiteral("unrecognized configuration is not reported as current"));

    const PatchManager patch(f.root.absolutePath(), f.client);
    const QDir client(f.client);
    const QString original = client.filePath(QStringLiteral("Data/A.txt"));
    const QString added = client.filePath(QStringLiteral("new/b.txt"));
#ifdef Q_OS_WIN
    const QString huge = QDir::toNativeSeparators(QDir(f.patch).filePath(QStringLiteral("large.bin")));
    const HANDLE sparse = CreateFileW(reinterpret_cast<LPCWSTR>(huge.utf16()), GENERIC_WRITE, 0,
                                     nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (check(sparse != INVALID_HANDLE_VALUE, QStringLiteral("create sparse low-space fixture"))) {
        DWORD ignored;
        LARGE_INTEGER size;
        size.QuadPart = 1LL << 42;
        const bool sized = DeviceIoControl(sparse, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &ignored, nullptr) &&
            SetFilePointerEx(sparse, size, nullptr, FILE_BEGIN) && SetEndOfFile(sparse);
        CloseHandle(sparse);
        if (check(sized, QStringLiteral("size sparse file above available disk space"))) {
            const auto tooLarge = patch.install(*version, ignore);
            check(!tooLarge.success && tooLarge.message.contains(QStringLiteral("磁盘空间不足")) &&
                      get(original) == "original", QStringLiteral("low disk space stops before mutation"), tooLarge.message);
        }
        QFile::remove(huge);
    }
    const QString failTarget = client.filePath(QStringLiteral("客户端.exe"));
    put(failTarget, "original launcher");
    HANDLE held = INVALID_HANDLE_VALUE;
    auto lockLast = [&](int, int, const QString &message) {
        if (!message.endsWith(QStringLiteral("客户端.exe")) ||
            !(message.startsWith(QStringLiteral("安装并验证")) || message.startsWith(QStringLiteral("恢复并验证"))))
            return;
        const QString path = QDir::toNativeSeparators(failTarget);
        held = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ, 0, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    };
    const auto failedInstall = patch.install(*version, lockLast);
    check(held != INVALID_HANDLE_VALUE && !failedInstall.success &&
              failedInstall.message.contains(QStringLiteral("已回滚")) &&
              get(original) == "original" && !QFileInfo::exists(added) && !patch.status().pending,
          QStringLiteral("install rolls back after two replacements if last file locks"), failedInstall.message);
    if (held != INVALID_HANDLE_VALUE)
        CloseHandle(held);
    held = INVALID_HANDLE_VALUE;
#endif
    const auto installed = patch.install(*version, ignore);
    if (!check(installed.success && get(original) == "patched" && get(added) == "new patch file" &&
                   QDir(client.filePath(QStringLiteral("Data"))).entryList(QDir::Files).contains(QStringLiteral("A.txt")),
               QStringLiteral("install replaces exact paths and preserves original Windows name casing"), installed.message))
        return;
    check(!patch.install(*version, ignore).success && patch.status().id == QStringLiteral("third"),
          QStringLiteral("duplicate install rejected and state remains active"));
    const PatchManager reopened(f.root.absolutePath(), f.client);
    check(reopened.status().id == QStringLiteral("third"), QStringLiteral("installed state reloads from disk"));
#ifdef Q_OS_WIN
    const auto failedRemove = reopened.uninstall(lockLast);
    check(held != INVALID_HANDLE_VALUE && !failedRemove.success &&
              failedRemove.message.contains(QStringLiteral("已回滚")) && get(original) == "patched" &&
              get(added) == "new patch file" && reopened.status().id == QStringLiteral("third"),
          QStringLiteral("uninstall rolls back changes when last target becomes locked"), failedRemove.message);
    if (held != INVALID_HANDLE_VALUE)
        CloseHandle(held);
    held = INVALID_HANDLE_VALUE;
    HANDLE heldDuringUndo = INVALID_HANDLE_VALUE;
    const auto pendingRemove = reopened.uninstall([&](int index, int total, const QString &message) {
        lockLast(index, total, message);
        if (held != INVALID_HANDLE_VALUE && heldDuringUndo == INVALID_HANDLE_VALUE) {
            const QString path = QDir::toNativeSeparators(original);
            heldDuringUndo = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ, 0, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
    });
    check(!pendingRemove.success && reopened.status().pending && reopened.status().id == QStringLiteral("third"),
          QStringLiteral("failed uninstall rollback keeps journal and installed status"), pendingRemove.message);
    if (held != INVALID_HANDLE_VALUE)
        CloseHandle(held);
    if (heldDuringUndo != INVALID_HANDLE_VALUE)
        CloseHandle(heldDuringUndo);
    const auto resumed = reopened.recover(ignore);
    check(resumed.success && !reopened.status().pending && get(original) == "patched",
          QStringLiteral("recovery retries a previously blocked uninstall rollback"), resumed.message);
#endif
    const QDir patchData(QDir(f.registry.collectionDir()).filePath(QStringLiteral("PatchData")));
    const QString state = patchData.filePath(QStringLiteral("State/patch_state.json"));
    const QString transaction = QJsonDocument::fromJson(get(state)).object().value(QStringLiteral("transactionId")).toString();
    const QString backup = patchData.filePath(QStringLiteral("Backup/") + transaction + QStringLiteral("/Data/A.txt"));
    check(QFile::rename(backup, backup + QStringLiteral(".moved")), QStringLiteral("isolate missing backup"));
    check(!reopened.uninstall(ignore).success && get(original) == "patched" &&
              reopened.status().id == QStringLiteral("third"), QStringLiteral("missing backup preserves active client"));
    check(QFile::rename(backup + QStringLiteral(".moved"), backup), QStringLiteral("restore test backup"));
    put(added, "user change");
    const auto removed = reopened.uninstall(ignore);
    check(removed.success && get(original) == "original" && !QFileInfo::exists(added) &&
              get(client.filePath(QStringLiteral("unrelated.keep"))) == "do not change" &&
              !QFileInfo::exists(client.filePath(QStringLiteral("new"))) && reopened.status().id.isEmpty(),
          QStringLiteral("uninstall restores original bytes and removes only installed additions"), removed.message);
    const QDir recovery(patchData.filePath(QStringLiteral("Recovery")));
    const QStringList recoveryDirs = recovery.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    check(recoveryDirs.size() == 1 &&
              get(recovery.filePath(recoveryDirs.value(0) + QStringLiteral("/new/b.txt"))) == "user change",
          QStringLiteral("uninstall preserves edits in Recovery"));
    check(!reopened.uninstall(ignore).success, QStringLiteral("repeat uninstall rejected"));

    QProcess crashed;
    crashed.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--crash-install"), f.root.absolutePath()});
    check(crashed.waitForFinished(30000) && crashed.exitCode() == 73,
          QStringLiteral("simulate process interruption after first apply"), QString::fromUtf8(crashed.readAllStandardError()));
    check(reopened.status().pending && get(original) == "patched",
          QStringLiteral("journal survives abrupt process shutdown"));
    const auto recovered = reopened.recover(ignore);
    check(recovered.success && get(original) == "original" && !reopened.status().pending,
          QStringLiteral("new instance recovers the interrupted transaction"), recovered.message);
}

QQuickItem *findItem(QQuickItem *root, const QString &name)
{
    if (root->objectName() == name)
        return root;
    for (QQuickItem *child : root->childItems()) {
        if (auto *found = findItem(child, name))
            return found;
    }
    return nullptr;
}

void ui(GameController &controller, bool launchButtonsOnly)
{
    QQmlApplicationEngine engine;
    QStringList warnings;
    QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine, [&](const QList<QQmlError> &errors) {
        for (const QQmlError &warning : errors)
            warnings << warning.toString();
    });
    engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
    engine.load(QUrl(QStringLiteral("qrc:/main.qml")));
    if (!check(!engine.rootObjects().isEmpty(), QStringLiteral("load real QML UI"), warnings.join(QLatin1Char('\n'))))
        return;
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QTest::qWait(400);
    QSignalSpy result(&controller, &GameController::operationFinished);
    auto *dialog = window->findChild<QObject *>(QStringLiteral("resultDialog"));
    const QList<QPair<QString, QString>> launchButtons = {
        {QStringLiteral("startServer"), QStringLiteral("启动服务端")},
        {QStringLiteral("stopServer"), QStringLiteral("关闭服务端")},
        {QStringLiteral("startRemote"), QStringLiteral("启动远程登录器")},
        {QStringLiteral("startClient"), QStringLiteral("启动客户端")},
        {QStringLiteral("stopClient"), QStringLiteral("关闭客户端")}
    };
    for (const auto &launch : launchButtons) {
        auto *control = findItem(window->contentItem(), launch.first);
        if (!check(control && control->isVisible(), QStringLiteral("find ") + launch.first))
            continue;
        result.clear();
        const QPoint center = control->mapToScene(QPointF(control->width() / 2, control->height() / 2)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
        check(result.size() == 1 && !result.first().at(0).toBool() &&
                  result.first().at(1).toString() == launch.second &&
                  result.first().at(2).toString().contains(QStringLiteral("请先选择")),
              QStringLiteral("click reaches controller for ") + launch.first,
              warnings.join(QLatin1Char('\n')));
        if (dialog)
            QMetaObject::invokeMethod(dialog, "close");
        QTest::qWait(150);
    }
    if (launchButtonsOnly) {
        auto *patchTab = findItem(window->contentItem(), QStringLiteral("navigationTab1"));
        if (check(patchTab, QStringLiteral("find patch tab"))) {
            const QPoint center = patchTab->mapToScene(QPointF(patchTab->width() / 2, patchTab->height() / 2)).toPoint();
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
            QTest::qWait(250);
            auto *patched = findItem(window->contentItem(), QStringLiteral("startPatchedClient"));
            check(patched && patched->isVisible(), QStringLiteral("shared client launch moved to patch page"));
            if (patched) {
                result.clear();
                QMetaObject::invokeMethod(patched, "clicked");
                check(result.size() == 1 && !result.first().at(0).toBool(), QStringLiteral("patch client launch reaches controller"));
                if (dialog)
                    QMetaObject::invokeMethod(dialog, "close");
            }
        }
        auto *tab = findItem(window->contentItem(), QStringLiteral("navigationTab4"));
        if (check(tab, QStringLiteral("find version launch tab"))) {
            const QPointF center = tab->mapToScene(QPointF(tab->width() / 2, tab->height() / 2));
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center.toPoint());
            QTest::qWait(250);
            auto *button = findItem(window->contentItem(), QStringLiteral("startVersionClient"));
            check(window->property("currentPage").toInt() == 4 && button && button->isVisible() &&
                      !button->isEnabled() && controller.metaObject()->indexOfMethod("startVersionClient()") >= 0,
                  QStringLiteral("the version launch action requires a selected version"));
        }
        check(warnings.isEmpty(), QStringLiteral("no QML runtime warnings"), warnings.join(QLatin1Char('\n')));
        return;
    }
    auto *tab = findItem(window->contentItem(), QStringLiteral("navigationTab2"));
    auto *box = findItem(window->contentItem(), QStringLiteral("versionBox"));
    auto *button = findItem(window->contentItem(), QStringLiteral("replacePaths"));
    auto *report = findItem(window->contentItem(), QStringLiteral("pathReport"));
    auto *scope = findItem(window->contentItem(), QStringLiteral("pathReplacementScope"));
    auto *detected = findItem(window->contentItem(), QStringLiteral("detectedPaths"));
    auto *status = findItem(window->contentItem(), QStringLiteral("pathStatusMessage"));
    if (!check(tab && box && button && report && scope && detected && status, QStringLiteral("find version selector and path tab")))
        return;
    const QPointF tabCenter = tab->mapToScene(QPointF(tab->width() / 2, tab->height() / 2));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, tabCenter.toPoint());
    QTest::qWait(300);
    check(window->property("currentPage").toInt() == 2 && button->isVisible(), QStringLiteral("navigate to 路径替换功能"));
    check(scope->property("text").toString() ==
              QStringLiteral("仅检查所选版本的 4 个文件\nSetup.ini  ·  Config.ini  ·  DBServer/dbsrc.ini  ·  Mir200/!Setup.txt"),
          QStringLiteral("path page shows exactly the four allowed files before replacement"));
    result.clear();
    QMetaObject::invokeMethod(button, "clicked");
    check(result.size() == 1 && !result.first().at(0).toBool() &&
              result.first().at(2).toString().contains(QStringLiteral("请先选择")),
          QStringLiteral("path button prompts when no version is selected"));
    if (dialog)
        QMetaObject::invokeMethod(dialog, "close");
    QMetaObject::invokeMethod(box, "activated", Q_ARG(int, 1));
    check(controller.selectedVersion() == QStringLiteral("璀璨合击") &&
              controller.gameCenterDir().contains(QStringLiteral("璀璨服务端")),
          QStringLiteral("version selector updates real service directory"));
    QMetaObject::invokeMethod(box, "activated", Q_ARG(int, 2));
    check(controller.selectedVersion() == QStringLiteral("情怀合击") &&
              controller.gameCenterDir().contains(QStringLiteral("情怀服务端")),
          QStringLiteral("switch updates server and launch targets"));
    check(controller.pathStatus() == 2 && detected->property("text").toString().contains(QStringLiteral("Mirserver")) &&
              status->property("text").toString().contains(QStringLiteral("需要替换")),
          QStringLiteral("selecting a version detects its old paths and displays warning"));
    result.clear();
    QMetaObject::invokeMethod(button, "clicked");
    check(result.wait(15000) && result.last().at(0).toBool() &&
              report->property("text").toString().contains(QStringLiteral("Config.ini")),
          QStringLiteral("path action renders the verified report in UI"), controller.pathReport());
    check(controller.pathStatus() == 1 && status->property("text").toString().contains(QStringLiteral("不需要替换")),
          QStringLiteral("replacement refreshes the displayed status"));
    QTest::qWait(150);
    check(warnings.isEmpty(), QStringLiteral("no QML runtime warnings"), warnings.join(QLatin1Char('\n')));
}

bool waitAction(GameController &controller, const QString &action, bool expected = true)
{
    QSignalSpy signal(&controller, &GameController::operationFinished);
    if (!check(QMetaObject::invokeMethod(&controller, action.toLatin1().constData()),
               QStringLiteral("invoke ") + action))
        return false;
    if (signal.isEmpty() && !signal.wait(390000)) {
        check(false, action, QStringLiteral("No completion signal"));
        return false;
    }
    const QList<QVariant> feedback = signal.last();
    const bool passed = check(feedback.at(0).toBool() == expected, action, feedback.at(2).toString());
    qInfo().noquote() << feedback.at(2).toString();
    return passed;
}
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    const QStringList args = app.arguments();
    const QString mode = args.value(1);
    if (mode == QStringLiteral("--reuse-base-client-child")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                          QDir(app.applicationDirPath()).filePath("test-settings"));
        GameController controller;
        QSignalSpy completed(&controller, &GameController::operationFinished);
        int selected = 0;
        for (int i = 1; i < controller.versions().size(); ++i) {
            if (!controller.versions().at(i).toMap().value("selectable").toBool()) continue;
            controller.selectVersion(i);
            check(!controller.busy(), QStringLiteral("switching prepared versions does not start extraction"));
            ++selected;
        }
        check(selected >= 2 && completed.isEmpty(), QStringLiteral("multiple versions reuse persisted original client"));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--base-client-once")) {
        QTemporaryDir temp;
        Fixture fixture(temp.path());
        fixture.setup();
        const QDir source(fixture.root.filePath("client-source"));
        put(source.filePath("data/common.wzl"), "original assets");
        put(source.filePath("Map/0.map"), "original map");
        put(source.filePath("wav/sound.lst"), "sound list");
        const QString archive = QDir(fixture.client).filePath(QStringLiteral("客户端_原始.rar"));
        QProcess rar;
        rar.setWorkingDirectory(source.absolutePath());
        rar.start(QStringLiteral("C:/Program Files/WinRAR/Rar.exe"), {"a", "-r", archive, "*"});
        check(rar.waitForFinished(30000) && rar.exitCode() == 0, QStringLiteral("create original client RAR"));
        check(fixture.registry.clientNeedsPreparation(), QStringLiteral("archive-only original client needs preparation"));
        const QString runner = fixture.root.filePath("AutoPyIntegration.exe");
        put(runner, get(app.applicationFilePath()));
        auto runChild = [&](const QString &mode) {
            QProcess child;
            child.start(runner, {mode, QStringLiteral("third")});
            const bool finished = child.waitForFinished(45000);
            check(finished && child.exitCode() == 0, mode, QString::fromLocal8Bit(child.readAllStandardError()));
        };
        runChild(QStringLiteral("--select-archive-child"));
        const QString statePath = fixture.root.filePath("config/base_client.json");
        const QByteArray state = get(statePath);
        check(!fixture.registry.clientNeedsPreparation() &&
              get(QDir(fixture.client).filePath("data/common.wzl")) == "original assets" &&
              QJsonDocument::fromJson(state).object().value("state").toString() == "ready",
              QStringLiteral("first selection extracts and atomically persists completion"));
        const QDir other(QDir(fixture.registry.collectionDir()).filePath(QStringLiteral("复用合击单机")));
        put(other.filePath(QStringLiteral("复用服务端/MirServer/GameCenter.exe")), "fixture");
        put(other.filePath(QStringLiteral("复用合击补丁/复用合击.exe")), "fixture");
        put(other.filePath(QStringLiteral("PSERVER/登录器远程配置服务器.exe")), "fixture");
        put(archive, "corrupt archive must never be reopened after completion");
        put(QDir(fixture.client).filePath("data/common.wzl"), "preserved edit");
        runChild(QStringLiteral("--reuse-base-client-child"));
        runChild(QStringLiteral("--reuse-base-client-child"));
        check(get(statePath) == state && get(QDir(fixture.client).filePath("data/common.wzl")) == "preserved edit",
              QStringLiteral("switching versions and restarts never re-extract or rewrite completion"));
        QTemporaryDir failedTemp;
        VersionRegistry failed(failedTemp.path());
        put(QDir(failed.clientDir()).filePath("broken.rar"), "invalid archive");
        QString error;
        check(!failed.prepareClient(&error) && failed.clientNeedsPreparation(),
              QStringLiteral("failed extraction never records completion"), error);
        if (!args.value(2).isEmpty()) {
            VersionRegistry actual(args.value(2));
            check(actual.prepareClient(&error) && !actual.clientNeedsPreparation(),
                  QStringLiteral("prepare actual original client"), error);
            check(actual.prepareClient(&error) && !actual.clientNeedsPreparation(),
                  QStringLiteral("actual original client preparation is idempotent"), error);
        }
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--server-controller-errors")) {
        QTemporaryDir temp;
        const QDir root(temp.path());
        const QString executable = root.filePath(QStringLiteral("AutoPyProcessFixture.exe"));
        const QString script = root.filePath(QStringLiteral("Control-BlueGameCenter.ps1"));
        put(executable, get(app.applicationFilePath()));
        put(script, get(QStringLiteral(":/scripts/Control-BlueGameCenter.ps1")));
        put(root.filePath(QStringLiteral("Config.ini")), QTextCodec::codecForName("GB18030")->fromUnicode(
            QStringLiteral("[GameConf]\r\nGameDirectory=%1\\\r\n").arg(QDir::toNativeSeparators(root.absolutePath()))));
        auto inspectFailure = [&](const QString &verification) {
            QElapsedTimer clock;
            clock.start();
            QProcess scriptProcess;
            const QString powershell = QDir(qEnvironmentVariable("SystemRoot")).filePath(
                QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe"));
            scriptProcess.start(powershell, {"-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass",
                "-File", script, "-GameCenterPath", executable, "-Action", "1", "-SkipServerVerification",
                "-TimeoutSeconds", "30", "-ControllerTimeoutSeconds", "2"});
            const bool finished = scriptProcess.waitForFinished(12000);
            const QByteArray output = scriptProcess.readAllStandardOutput();
            const QJsonObject result = QJsonDocument::fromJson(output).object();
            check(finished && scriptProcess.exitCode() != 0 &&
                  result.value("verification").toString() == verification && clock.elapsed() < 10000,
                  verification + QStringLiteral(" returns a bounded structured failure"),
                  QString::fromLocal8Bit(output + scriptProcess.readAllStandardError()));
        };
        QProcess noWindow;
        noWindow.start(executable, QStringList{});
        if (check(noWindow.waitForStarted(), QStringLiteral("start controller fixture without a window"))) {
            QTest::qWait(500);
            inspectFailure(QStringLiteral("controller_unavailable"));
        }
        noWindow.kill();
        noWindow.waitForFinished();
#ifdef Q_OS_WIN
        STARTUPINFOW startup = {};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process = {};
        const QString native = QDir::toNativeSeparators(executable);
        const bool created = CreateProcessW(reinterpret_cast<LPCWSTR>(native.utf16()), nullptr,
            nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
        if (check(created, QStringLiteral("create suspended controller fixture"))) {
            inspectFailure(QStringLiteral("controller_suspended"));
            TerminateProcess(process.hProcess, 0);
            WaitForSingleObject(process.hProcess, 5000);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        }
        Fixture fixture(temp.path());
        fixture.setup();
        put(QDir(fixture.server).filePath("GameCenter.exe"), get(app.applicationFilePath()));
        put(QDir(fixture.server).filePath("Mir200/M2Server.exe"), "fixture");
        for (const QString &relative : PathReplacement::targetFiles())
            put(QDir(fixture.server).filePath(relative), "[GameConf]\r\nGameDirectory=D:\\MirServer\\\r\nPath=D:\\MirServer\\Data\\\r\n");
        const QString nativeController = QDir::toNativeSeparators(QDir(fixture.server).filePath("GameCenter.exe"));
        process = {};
        if (check(CreateProcessW(reinterpret_cast<LPCWSTR>(nativeController.utf16()), nullptr,
                    nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process),
                  QStringLiteral("create selected-version suspended fixture"))) {
            const QString runner = root.filePath("AutoPyIntegration.exe");
            put(runner, get(app.applicationFilePath()));
            QProcess child;
            child.start(runner, {QStringLiteral("--server-unavailable-child"), QStringLiteral("third")});
            const bool finished = child.waitForFinished(15000);
            check(finished && child.exitCode() == 0,
                  QStringLiteral("suspended controller failure restores selected-version UI"),
                  QString::fromLocal8Bit(child.readAllStandardError()));
            TerminateProcess(process.hProcess, 0);
            WaitForSingleObject(process.hProcess, 5000);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        }
#endif
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--select-archive-child")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                          QDir(app.applicationDirPath()).filePath("test-settings"));
        QString selectedName;
        {
            GameController controller;
            QSignalSpy completed(&controller, &GameController::operationFinished);
            for (int i = 1; i < controller.versions().size(); ++i) {
                if (controller.versions().at(i).toMap().value("id").toString() == args.value(2)) {
                    controller.selectVersion(i);
                    break;
                }
            }
            check(controller.busy(), QStringLiteral("selection starts background extraction"));
            if (completed.isEmpty()) completed.wait(30000);
            check(!completed.isEmpty() && completed.last().first().toBool() && !controller.busy(),
                  QStringLiteral("selection finishes extraction and restores UI"), controller.versionMessage());
            selectedName = controller.selectedVersion();
            check(!selectedName.isEmpty(), QStringLiteral("extracted version becomes selected"));
        }
        GameController restored;
        check(restored.selectedVersion() == selectedName && !selectedName.isEmpty(),
              QStringLiteral("selected version persists across controller restart"));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--registry-archives")) {
        QTemporaryDir temp;
        VersionRegistry registry(temp.path());
        const QDir collection(registry.collectionDir());
        const QStringList names = {QStringLiteral("璀璨"), QStringLiteral("情怀"),
            QStringLiteral("神龙"), QStringLiteral("魔尊"), QStringLiteral("龍腾")};
        for (const QString &name : names)
            put(collection.filePath(name + QStringLiteral("合击单机/版本.rar")), "fixture");
        QString error;
        check(registry.reload(&error) && registry.choices().size() == 6,
              QStringLiteral("discover all five archive-only packages without a config"), error);
        const QByteArray persisted = get(registry.configPath());
        VersionRegistry restarted(temp.path());
        check(restarted.reload(&error) && restarted.choices() == registry.choices() &&
              get(registry.configPath()) == persisted,
              QStringLiteral("restart retains IDs, paths and avoids duplicate writes"), error);
        for (const QVariant &row : registry.choices().mid(1)) {
            const auto item = row.toMap();
            check(item.value("name").toString().contains(QStringLiteral("待解压")) &&
                  item.value("selectable").toBool(), QStringLiteral("archive version is visible and selectable"));
        }
        put(collection.filePath(QStringLiteral("新增合击单机/版本.rar")), "fixture");
        check(restarted.reload(&error) && restarted.choices().size() == 7,
              QStringLiteral("refresh discovers and persists later packages"), error);
        const QString id = restarted.choices().last().toMap().value("id").toString();
        check(!restarted.extractVersion(id, &error), QStringLiteral("corrupt archive reports extraction failure"));
        const QDir source(QDir(temp.path()).filePath(QStringLiteral("压缩源")));
        put(source.filePath(QStringLiteral("新增服务端/MirServer/GameCenter.exe")), "fixture");
        put(source.filePath(QStringLiteral("PSERVER/登录器远程配置服务器.exe")), "fixture");
        put(source.filePath(QStringLiteral("新增合击补丁/实际登录器.exe")), "fixture");
        const QString archive = collection.filePath(QStringLiteral("新增合击单机/完整.rar"));
        QFile::remove(collection.filePath(QStringLiteral("新增合击单机/版本.rar")));
        QProcess rar;
        rar.setWorkingDirectory(source.absolutePath());
        rar.start(QStringLiteral("C:/Program Files/WinRAR/Rar.exe"), {"a", "-r", archive, "*"});
        check(rar.waitForFinished(30000) && rar.exitCode() == 0, QStringLiteral("create real RAR fixture"));
        const QString runner = QDir(temp.path()).filePath("AutoPyIntegration.exe");
        put(runner, get(app.applicationFilePath()));
        QProcess child;
        child.start(runner, {QStringLiteral("--select-archive-child"), id});
        check(child.waitForFinished(45000) && child.exitCode() == 0,
              QStringLiteral("controller selects, extracts and restores version after restart"),
              QString::fromLocal8Bit(child.readAllStandardError()));
        check(restarted.reload(&error) && restarted.extractVersion(id, &error),
              QStringLiteral("extract RAR and refresh generated paths"), error);
        const auto *version = restarted.find(id);
        check(version && version->issues.isEmpty() && version->clientExe == QStringLiteral("实际登录器.exe"),
              QStringLiteral("detect actual launcher after extraction"));
        check(restarted.extractVersion(id, &error), QStringLiteral("already extracted package is reused"), error);
        VersionRegistry finalReload(temp.path());
        check(finalReload.reload(&error) && finalReload.find(id) && finalReload.find(id)->issues.isEmpty(),
              QStringLiteral("extracted paths persist after restart"), error);
        if (!args.value(2).isEmpty()) {
            VersionRegistry actual(args.value(2));
            check(actual.reload(&error) && actual.choices().size() == 6,
                  QStringLiteral("actual executable directory discovers all five versions"), error);
            for (const QVariant &row : actual.choices()) qInfo().noquote() << row.toMap().value("name").toString();
        }
        return failures ? 1 : 0;
    }
    if (QFileInfo(app.applicationFilePath()).fileName() == QStringLiteral("AutoPyProcessFixture.exe")) {
#ifdef Q_OS_WIN
        // 测试进程不保留控制台窗口，避免控制台关闭信号干扰隔离测试。
        FreeConsole();
#endif
        QTimer::singleShot(120000, &app, &QCoreApplication::quit);
        return app.exec();
    }
    if (mode == QStringLiteral("--launcher-lifecycle")) {
        launcherLifecycle();
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--controller-lifecycle")) {
        QTemporaryDir temp(QDir::temp().filePath(QStringLiteral("AutoPy 客户端联动 [测试]-XXXXXX")));
        Fixture f(temp.path());
        f.setup();
        const QByteArray binary = get(app.applicationFilePath());
        put(f.remote, binary);
        put(QDir(f.patch).filePath(QStringLiteral("AutoPyProcessFixture.exe")), binary);
        put(QDir(f.patch).filePath(QStringLiteral("bluem2_client.dat")), "fixture module");
        put(QDir(f.client).filePath(QStringLiteral("Data/Public.wzl")), "fixture archive");
        put(QDir(f.client).filePath(QStringLiteral("Map/0.map")), "fixture map");
        // 远程登录器和生成的客户端都运行专用测试进程，避免启动真实游戏。
        QJsonObject config = QJsonDocument::fromJson(get(f.registry.configPath())).object();
        QJsonArray items = config.value(QStringLiteral("versions")).toArray();
        QJsonObject third = items.last().toObject();
        third.insert(QStringLiteral("clientExe"), QStringLiteral("AutoPyProcessFixture.exe"));
        third.insert(QStringLiteral("remoteLauncher"), QStringLiteral("登录器/AutoPyProcessFixture.exe"));
        items.replace(items.size() - 1, third);
        config.insert(QStringLiteral("versions"), items);
        put(f.registry.configPath(), QJsonDocument(config).toJson());
        put(QDir(QFileInfo(f.remote).absolutePath()).filePath(QStringLiteral("AutoPyProcessFixture.exe")), binary);
        const QString runner = f.root.filePath(QStringLiteral("AutoPyIntegration.exe"));
        put(runner, binary);
        QProcess child;
        child.start(runner, {QStringLiteral("--controller-lifecycle-child"), QStringLiteral("third")});
        const bool finished = child.waitForFinished(90000);
        const QString output = QString::fromLocal8Bit(child.readAllStandardError());
        check(finished && child.exitCode() == 0,
              QStringLiteral("controller lifecycle in isolated version fixture"), output);
        qInfo().noquote() << output;
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--server-preflight")) {
        QTemporaryDir temp(QDir::temp().filePath(QStringLiteral("AutoPy 服务端预检 [测试]-XXXXXX")));
        Fixture f(temp.path());
        f.setup();
        const QDir package(QDir(f.registry.collectionDir()).filePath(QStringLiteral("新增合击单机")));
        const QString discovered = package.filePath(QStringLiteral("新增服务端/MirServer"));
        put(package.filePath(QStringLiteral("新增合击补丁/新增合击.exe")), "fixture");
        put(package.filePath(QStringLiteral("PSERVER/登录器远程配置服务器.exe")), "fixture");
        for (const QString &server : {f.server, discovered}) {
            put(QDir(server).filePath(QStringLiteral("GameCenter.exe")), "invalid fixture executable");
            put(QDir(server).filePath(QStringLiteral("Mir200/M2Server.exe")), "fixture");
            for (const QString &relative : PathReplacement::targetFiles())
                put(QDir(server).filePath(relative), "[GameConf]\r\nGameDirectory=D:\\Mirserver\\\r\nPath=D:\\Mirserver\\Data\\\r\n");
        }
        QString error;
        check(f.registry.reload(&error), QStringLiteral("load configured and newly discovered preflight fixtures"), error);
        const QString runner = f.root.filePath(QStringLiteral("AutoPyIntegration.exe"));
        put(runner, get(app.applicationFilePath()));
        for (const QVariant &choice : f.registry.choices()) {
            const QString id = choice.toMap().value(QStringLiteral("id")).toString();
            if (!f.registry.find(id))
                continue;
            QProcess child;
            child.start(runner, {QStringLiteral("--server-preflight-child"), id});
            const bool finished = child.waitForFinished(45000);
            const QString output = QString::fromLocal8Bit(child.readAllStandardError());
            check(finished && child.exitCode() == 0, QStringLiteral("server preflight for ") + id, output);
            qInfo().noquote() << output;
        }
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--crash-install")) {
        Fixture f(args.value(2));
        QString error;
        if (!f.registry.reload(&error))
            return 2;
        const auto *version = f.registry.find(QStringLiteral("third"));
        if (!version)
            return 2;
        PatchManager(f.root.absolutePath(), f.client).install(*version, [](int, int, const QString &message) {
            if (message.startsWith(QStringLiteral("安装并验证 new/")))
                std::_Exit(73);
        });
        return 3;
    }
    if (mode.isEmpty()) {
        synthetic();
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--version-clients")) {
        versionClients();
        return failures ? 1 : 0;
    }
    const QString appDir = app.applicationDirPath();
    if (mode == QStringLiteral("--replace-all")) {
        const QString root = args.value(2, appDir);
        VersionRegistry registry(root);
        QString error;
        if (!check(registry.reload(&error), QStringLiteral("runtime version JSON"), error))
            return 1;
        for (const QString &id : {QStringLiteral("cuican"), QStringLiteral("qinghuai")}) {
            const auto *version = registry.find(id);
            if (!check(version != nullptr, id))
                continue;
            const auto result = PathReplacement::run(root, *version);
            check(result.operation.success, id, result.operation.message);
            qInfo().noquote() << result.operation.message;
        }
        return failures ? 1 : 0;
    }
    QTemporaryDir settings;
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    GameController controller;
    if (mode == QStringLiteral("--ui") || mode == QStringLiteral("--launch-buttons")) {
        ui(controller, mode == QStringLiteral("--launch-buttons"));
        return failures ? 1 : 0;
    }
    const QString id = args.value(2);
    for (int i = 1; i < controller.versions().size(); ++i) {
        if (controller.versions().at(i).toMap().value(QStringLiteral("id")).toString() == id)
            controller.selectVersion(i);
    }
    check(!controller.selectedVersion().isEmpty(), QStringLiteral("select real version ") + id);
    if (mode == QStringLiteral("--server-unavailable-child")) {
        QElapsedTimer clock;
        clock.start();
        waitAction(controller, QStringLiteral("startGameCenter"), false);
        check(!controller.busy() && controller.startStatus() == 3 && clock.elapsed() < 10000,
              QStringLiteral("suspended controller fails promptly and releases busy state"));
        controller.selectVersion(0);
        check(controller.selectedVersion().isEmpty(), QStringLiteral("version selection works after failure"));
    } else if (mode == QStringLiteral("--server-preflight-child")) {
        QElapsedTimer clock;
        clock.start();
        waitAction(controller, QStringLiteral("startGameCenter"), false);
        check(controller.pathStatus() == 1 && !controller.busy() && controller.startStatus() == 3 && clock.elapsed() < 15000,
              QStringLiteral("start repairs all four paths and releases busy state on launch failure"), controller.pathReport());
        const QString config = QDir(controller.gameCenterDir()).filePath(QStringLiteral("Config.ini"));
        const QString native = QDir::toNativeSeparators(controller.gameCenterDir());
        auto *codec = QTextCodec::codecForName("GB18030");
        const QByteArray foreign = codec->fromUnicode(QStringLiteral("[GameConf]\r\nGameDirectory=D:\\OtherServer\\\r\nPath=%1\\Data\\\r\n").arg(native));
        put(config, foreign);
        clock.restart();
        waitAction(controller, QStringLiteral("startGameCenter"), false);
        check(!controller.busy() && controller.startStatus() == 3 && clock.elapsed() < 10000 && get(config) == foreign,
              QStringLiteral("unrecognized foreign GameDirectory fails immediately without starting or waiting for M2"));
        put(config, codec->fromUnicode(QStringLiteral("[GameConf]\r\nGameDirectory=%1\\\r\nPath=%1\\Data\\\r\n").arg(native)));
        const QString missing = QDir(controller.gameCenterDir()).filePath(QStringLiteral("DBServer/dbsrc.ini"));
        QFile::remove(missing);
        clock.restart();
        waitAction(controller, QStringLiteral("startGameCenter"), false);
        check(!controller.busy() && controller.startStatus() == 3 && controller.pathStatus() == 3 && clock.elapsed() < 5000,
              QStringLiteral("incomplete configuration stops before launching and unlocks the interface"));
    } else if (mode == QStringLiteral("--controller-lifecycle-child")) {
        waitAction(controller, QStringLiteral("startClient"));
        check(controller.versionClientStatus() == 2 && controller.pServerStatus() == 2 && !controller.busy(),
              QStringLiteral("remote and generated client both report successful startup"));
        waitAction(controller, QStringLiteral("startClient"), false);
        check(controller.pServerStatus() == 2 && controller.pServerStatusMessage().contains(QStringLiteral("已经启动")),
              QStringLiteral("repeat client launch reuses remote"));
        waitAction(controller, QStringLiteral("stopClient"));
        check(controller.clientStopStatus() == 2 && controller.pServerStatus() == 2 && !controller.busy(),
              QStringLiteral("both shutdown outcomes are exposed to QML"));
        waitAction(controller, QStringLiteral("startVersionClient"));
        waitAction(controller, QStringLiteral("stopClient"));
        const QString remote = controller.remoteLauncher();
        check(QFile::rename(remote, remote + QStringLiteral(".disabled")), QStringLiteral("isolate missing remote"));
        waitAction(controller, QStringLiteral("startClient"), false);
        QString error;
        check(controller.pServerStatus() == 3 && controller.versionClientStatus() == 3 &&
                  ProcessLauncher::runningClient(controller.versionClientDir(), {}, &error).isEmpty(),
              QStringLiteral("remote failure prevents client startup and exposes both failures"));
    } else if (mode == QStringLiteral("--server")) {
        const bool started = waitAction(controller, QStringLiteral("startGameCenter"));
        check(started && controller.startStatus() == 2 && !controller.busy() && controller.pathStatus() == 1,
              QStringLiteral("real startup completes and unlocks the interface with matching configuration"));
        const QString engineDir = QDir(controller.gameCenterDir()).filePath(QStringLiteral("Mir200"));
        const QString expectedEngine = QDir(engineDir).filePath(QStringLiteral("M2Server.exe"));
        QString error;
        const QString running = ProcessLauncher::runningClient(engineDir, {QStringLiteral("M2Server.exe")}, &error);
        check(started && QDir::fromNativeSeparators(running).compare(QDir::fromNativeSeparators(expectedEngine), Qt::CaseInsensitive) == 0,
              QStringLiteral("running M2 belongs to the selected version directory"), running + QLatin1Char('\n') + error);
        waitAction(controller, QStringLiteral("stopGameCenter"));
        error.clear();
        check(controller.stopStatus() == 2 && !controller.busy() &&
                  ProcessLauncher::runningClient(engineDir, {QStringLiteral("M2Server.exe")}, &error).isEmpty() && error.isEmpty(),
              QStringLiteral("real shutdown confirms engine exit and unlocks the interface"), error);
    } else if (mode == QStringLiteral("--remote")) {
        waitAction(controller, QStringLiteral("startPServer"));
    } else if (mode == QStringLiteral("--install")) {
        waitAction(controller, QStringLiteral("installPatch"));
        check(controller.patchStatus().contains(controller.selectedVersion()), QStringLiteral("verify installed status"));
    } else if (mode == QStringLiteral("--uninstall")) {
        check(controller.patchStatus().startsWith(QStringLiteral("已安装")), QStringLiteral("relaunch reads installed status"),
              controller.patchStatus());
        waitAction(controller, QStringLiteral("uninstallPatch"));
        check(controller.patchStatus() == QStringLiteral("未安装"), QStringLiteral("verify cleared state"));
    } else if (mode == QStringLiteral("--version-client")) {
        waitAction(controller, QStringLiteral("startVersionClient"));
    } else if (mode == QStringLiteral("--client")) {
        if (waitAction(controller, QStringLiteral("startPatchedClient")))
            waitAction(controller, QStringLiteral("uninstallPatch"), false);
    } else if (mode == QStringLiteral("--reject-client")) {
        waitAction(controller, QStringLiteral("startPatchedClient"), false);
    } else {
        check(false, QStringLiteral("unknown test mode ") + mode);
    }
    return failures ? 1 : 0;
}
