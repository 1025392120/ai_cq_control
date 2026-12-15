#include "VersionPackageCleaner.h"
#include "ClientLauncher.h"
#include "FileOperations.h"
#include "PatchManager.h"
#include "PathReplacement.h"
#include "VersionRegistry.h"
#include "VersionClientLauncher.h"
#include "VersionRuntimeInspector.h"
#include "gamecontroller.h"

#include <QDir>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWindow>
#include <QQuickTextDocument>
#include <QSettings>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QTest>
#include <QTextCodec>
#include <QTextDocument>
#include <QTextCursor>
#include <QTimer>
#include <QtConcurrent>
#include <cstdlib>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <winioctl.h>
#include <tlhelp32.h>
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

void desktopClientLaunch(const QString &configurationRoot)
{
#ifdef Q_OS_WIN
    QTemporaryDir temporary(QDir::temp().filePath(QStringLiteral("AutoPy 桌面启动 [验收]-XXXXXX")));
    if (!check(temporary.isValid(), QStringLiteral("create isolated desktop-launch fixture"))) return;
    const QDir root(temporary.path());
    const QDir collection(root.filePath(QStringLiteral("cqbb")));
    const QString base = collection.filePath(QStringLiteral("client"));
    QDir().mkpath(base);
    const QByteArray binary = get(QCoreApplication::applicationFilePath());
    const QJsonArray configured = QJsonDocument::fromJson(get(QDir(configurationRoot).filePath(
        QStringLiteral("config/combined_versions.json")))).object().value(QStringLiteral("versions")).toArray();
    QList<VersionInfo> versions;
    const QByteArray previous = qgetenv("AUTOPY_CLIENT_PARENT_ONLY");
    qputenv("AUTOPY_CLIENT_PARENT_ONLY", "must-not-reach-the-client");
    for (const QJsonValue &item : configured) {
        const QJsonObject row = item.toObject();
        if (!row.value(QStringLiteral("enabled")).toBool(true) ||
            row.value(QStringLiteral("clientExe")).toString().isEmpty()) continue;
        VersionInfo version;
        version.id = row.value(QStringLiteral("id")).toString();
        version.name = row.value(QStringLiteral("name")).toString();
        version.clientExe = row.value(QStringLiteral("clientExe")).toString();
        version.package = collection.filePath(row.value(QStringLiteral("packageDir")).toString());
        const QDir client(VersionClientLauncher::directory(version));
        put(client.filePath(version.clientExe), binary);
        put(client.filePath(QStringLiteral("bluem2_client.dat")), "fixture module");
        put(client.filePath(QStringLiteral(".autopy-shell-probe")), "isolated fixture");
        put(client.filePath(QStringLiteral(".autopy-client.json")), QJsonDocument(QJsonObject{
            {"schemaVersion", 1}, {"versionId", version.id}, {"launcher", version.clientExe}}).toJson());
        auto future = QtConcurrent::run([&root, &base, version] {
            return VersionClientLauncher::start(root.absolutePath(), base, version);
        });
        while (!future.isFinished()) QTest::qWait(20);
        const OperationResult result = future.result();
        if (!check(result.success, QStringLiteral("desktop launch: ") + version.name, result.message)) continue;
        versions.append(version);
        const QJsonObject trace = QJsonDocument::fromJson(get(client.filePath(
            QStringLiteral("desktop-launch.json")))).object();
        check(QDir::cleanPath(trace.value("directory").toString()).compare(client.absolutePath(), Qt::CaseInsensitive) == 0 &&
                  trace.value("arguments").toArray().isEmpty() && trace.value("parentEnvironment").toString().isEmpty() &&
                  trace.value("parentName").toString().compare(QStringLiteral("explorer.exe"), Qt::CaseInsensitive) == 0,
              QStringLiteral("desktop context, literal directory and empty arguments: ") + version.name,
              QString::fromUtf8(QJsonDocument(trace).toJson()));
        QString error;
        qint64 processId = 0;
        check(ProcessLauncher::runningClient(client.absolutePath(), {}, &error, &processId).endsWith(
                  version.clientExe, Qt::CaseInsensitive) && processId == trace.value("pid").toString().toLongLong() && error.isEmpty(),
              QStringLiteral("reported PID belongs to selected version: ") + version.name, error);
        const auto repeated = VersionClientLauncher::start(root.absolutePath(), base, version);
        check(!repeated.success && repeated.message.contains(QStringLiteral("已在运行")),
              QStringLiteral("duplicate launch blocked: ") + version.name, repeated.message);
    }
    if (previous.isNull()) qunsetenv("AUTOPY_CLIENT_PARENT_ONLY");
    else qputenv("AUTOPY_CLIENT_PARENT_ONLY", previous);
    check(versions.size() >= 2, QStringLiteral("multiple configured versions use the shared launch implementation"));
    for (int i = 0; i < versions.size(); ++i) {
        const QString directory = VersionClientLauncher::directory(versions.at(i));
        put(QDir(directory).filePath(QStringLiteral("desktop-stop.flag")), "stop only this fixture");
        QElapsedTimer timer;
        timer.start();
        QString error;
        while (!ProcessLauncher::runningClient(directory, {}, &error).isEmpty() && timer.elapsed() < 5000)
            QTest::qWait(50);
        check(ProcessLauncher::runningClient(directory, {}, &error).isEmpty() && error.isEmpty(),
              QStringLiteral("selected fixture exits: ") + versions.at(i).name, error);
        if (i + 1 < versions.size())
            check(!ProcessLauncher::runningClient(VersionClientLauncher::directory(versions.at(i + 1)), {}, &error).isEmpty(),
                  QStringLiteral("other version remains alive after selected fixture exits"), error);
    }
    qInfo() << "DESKTOP_LAUNCH_VERSION_COUNT" << versions.size();
#else
    Q_UNUSED(configurationRoot)
#endif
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
    const QDir added(QDir(f.registry.collectionDir()).filePath(QStringLiteral("qingyunOffline")));
    const QDir patchB(added.filePath(QStringLiteral("青云合击补丁")));
    put(patchA.filePath(QStringLiteral("bluem2_client.dat")), "module A");
    put(patchB.filePath(QStringLiteral("bluem2_client.dat")), "module B");
    put(patchB.filePath(QStringLiteral("青云合击.exe")), "fixture launcher");
    put(added.filePath(QStringLiteral("MirServer/GameCenter.exe")), "fixture");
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

void offlineDiscovery()
{
    QTemporaryDir temp(QDir::temp().filePath(QStringLiteral("AutoPy Offline 自动识别 [测试]-XXXXXX")));
    if (!check(temp.isValid(), QStringLiteral("create isolated Offline discovery fixture"))) return;
    VersionRegistry registry(temp.path());
    const QDir collection(registry.collectionDir());
    const auto makePackage = [&](const QString &folder, const QString &patch, const QStringList &executables) {
        const QDir package(collection.filePath(folder));
        put(package.filePath(QStringLiteral("MirServer/GameCenter.exe")), "fixture");
        put(package.filePath(QStringLiteral("PSERVER/登录器远程配置服务器.exe")), "fixture");
        for (const QString &file : PathReplacement::targetFiles())
            put(package.filePath(QStringLiteral("MirServer/") + file), "Path=D:\\MirServer\\Data\\\r\n");
        put(package.filePath(patch + QStringLiteral("/bluem2_client.dat")), "module");
        for (const QString &exe : executables) put(package.filePath(patch + QLatin1Char('/') + exe), "fixture");
    };
    makePackage("qingyunOffline", QStringLiteral("青云合击补丁"), {QStringLiteral("青云合击.exe")});
    makePackage("ambiguousOffline", QStringLiteral("第一套补丁"), {"a.exe"});
    put(collection.filePath(QStringLiteral("ambiguousOffline/第二套补丁/b.exe")), "fixture");
    makePackage("multiExeOffline", QStringLiteral("多登录器补丁"), {"a.exe", "b.exe"});
    makePackage("preferredOffline", QStringLiteral("同名合击补丁"), {QStringLiteral("同名合击.exe"), "tool.exe"});
    makePackage("soleOffline", QStringLiteral("不一致合击补丁"), {QStringLiteral("配套登录器.exe")});
    makePackage("mixedOFFLINE", QStringLiteral("大小写合击补丁"), {QStringLiteral("大小写合击.exe")});
    makePackage(QStringLiteral("旧规则合击单机"), QStringLiteral("旧规则合击补丁"), {QStringLiteral("旧规则合击.exe")});
    QDir().mkpath(collection.filePath(QStringLiteral("PatchData")));
    QDir().mkpath(collection.filePath(QStringLiteral("Offline")));
    put(collection.filePath(QStringLiteral("client/data/base.wzl")), "base");
    put(collection.filePath(QStringLiteral("client/Map/0.map")), "map");

    const QDir manual(collection.filePath(QStringLiteral("manualOffline")));
    put(manual.filePath(QStringLiteral("自定义引擎/GameCenter.exe")), "fixture");
    put(manual.filePath(QStringLiteral("登录/配置器.exe")), "fixture");
    put(manual.filePath(QStringLiteral("资源/客户端.exe")), "fixture");
    const QJsonObject manualItem{{"id", "manual"}, {"name", QStringLiteral("手工版本")},
        {"packageDir", "manualOffline"}, {"serverDir", QStringLiteral("自定义引擎")}, {"serverExe", "GameCenter.exe"},
        {"patchDir", QStringLiteral("资源")}, {"remoteLauncher", QStringLiteral("登录/配置器.exe")},
        {"clientExe", QStringLiteral("客户端.exe")}, {"enabled", true}, {"autoDetected", false}};
    put(registry.configPath(), QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"versions", QJsonArray{manualItem}}}).toJson());
    const auto findPackage = [&](const QString &folder) -> const VersionInfo * {
        for (const QVariant &choice : registry.choices()) {
            const auto *version = registry.find(choice.toMap().value("id").toString());
            if (version && version->package == collection.filePath(folder)) return version;
        }
        return nullptr;
    };
    QString error;
    if (!check(registry.reload(&error), QStringLiteral("discover direct MirServer Offline packages"), error)) return;
    const auto *qingyun = findPackage("qingyunOffline");
    if (!check(qingyun && qingyun->name == QStringLiteral("青云合击") && qingyun->issues.isEmpty() &&
              qingyun->serverDir == collection.filePath("qingyunOffline/MirServer") &&
              qingyun->clientExe == QStringLiteral("青云合击.exe"),
              QStringLiteral("English package uses its direct MirServer and Chinese patch name"))) return;
    check(findPackage("mixedOFFLINE") && !findPackage(QStringLiteral("旧规则合击单机")) && !findPackage("Offline"),
          QStringLiteral("Offline matching ignores case and excludes the removed naming rule and bare suffix"));
    check(findPackage("ambiguousOffline") && findPackage("ambiguousOffline")->patchDir.isEmpty() &&
              findPackage("ambiguousOffline")->issues.join(QString()).contains(QStringLiteral("多个补丁目录")),
          QStringLiteral("multiple patch folders report ambiguity without selecting a path"));
    check(findPackage("multiExeOffline") && findPackage("multiExeOffline")->clientExe.isEmpty() &&
              !findPackage("multiExeOffline")->issues.isEmpty(),
          QStringLiteral("multiple unmatched launchers are reported without guessing"));
    check(findPackage("preferredOffline") && findPackage("preferredOffline")->clientExe == QStringLiteral("同名合击.exe") &&
              findPackage("soleOffline") && findPackage("soleOffline")->clientExe == QStringLiteral("配套登录器.exe"),
          QStringLiteral("prefer the matching launcher or the unique executable"));
    check(findPackage("manualOffline") && findPackage("manualOffline")->id == "manual" &&
              findPackage("manualOffline")->serverDir == manual.filePath(QStringLiteral("自定义引擎")) &&
              findPackage("manualOffline")->issues.isEmpty(), QStringLiteral("manual paths stay authoritative"));
    const QByteArray persisted = get(registry.configPath());
    const QVariantList choices = registry.choices();
    check(registry.reload(&error) && registry.choices() == choices && get(registry.configPath()) == persisted,
          QStringLiteral("repeat refresh retains IDs and ambiguous entries without duplicate writes"), error);

    QJsonObject config = QJsonDocument::fromJson(persisted).object();
    QJsonArray versions = config.value("versions").toArray();
    int qingyunIndex = -1;
    for (int i = 0; i < versions.size(); ++i) {
        QJsonObject item = versions.at(i).toObject();
        if (item.value("packageDir").toString() != "qingyunOffline") continue;
        qingyunIndex = i;
        item.insert("id", "retained-qingyun");
        item.insert("name", QStringLiteral("自定义青云名称"));
        item.insert("enabled", false);
        item.insert("serverDir", QStringLiteral("旧服务端/MirServer"));
        item.insert("legacyServerRoots", QJsonArray{QStringLiteral("E:/旧服务端")});
        versions.replace(i, item);
    }
    if (!check(qingyunIndex >= 0, QStringLiteral("locate persisted automatic version"))) return;
    config.insert("versions", versions);
    put(registry.configPath(), QJsonDocument(config).toJson());
    if (!check(registry.reload(&error), QStringLiteral("refresh an existing automatic record"), error)) return;
    const QJsonObject retained = QJsonDocument::fromJson(get(registry.configPath())).object()
        .value("versions").toArray().at(qingyunIndex).toObject();
    check(!registry.find("retained-qingyun") && retained.value("id").toString() == "retained-qingyun" &&
              retained.value("name").toString() == QStringLiteral("自定义青云名称") && !retained.value("enabled").toBool() &&
              retained.value("serverDir").toString() == "MirServer" &&
              retained.value("legacyServerRoots").toArray().contains(QStringLiteral("E:/旧服务端")),
          QStringLiteral("automatic path refresh preserves existing ID, custom name, disabled state and legacy roots"));
    config = QJsonDocument::fromJson(get(registry.configPath())).object();
    versions = config.value("versions").toArray();
    QJsonObject enabled = versions.at(qingyunIndex).toObject();
    enabled.insert("enabled", true);
    versions.replace(qingyunIndex, enabled);
    config.insert("versions", versions);
    put(registry.configPath(), QJsonDocument(config).toJson());
    const QString runner = QDir(temp.path()).filePath("AutoPyIntegration.exe");
    put(runner, get(QCoreApplication::applicationFilePath()));
    QProcess child;
    child.start(runner, {QStringLiteral("--select-archive-child"), QStringLiteral("retained-qingyun")});
    const bool finished = child.waitForFinished(45000);
    const QString output = QString::fromLocal8Bit(child.readAllStandardError());
    qInfo().noquote() << output;
    check(finished && child.exitCode() == 0, QStringLiteral("select discovered Offline version and automatically configure its paths"), output);
    check(registry.reload(&error) && findPackage("qingyunOffline") &&
              PathReplacement::inspect(*findPackage("qingyunOffline")).status == 1,
          QStringLiteral("all four direct MirServer configuration paths are current after selection"), error);

    const auto hasPersistedPackage = [&](const QString &folder) {
        const QJsonArray saved = QJsonDocument::fromJson(get(registry.configPath())).object().value("versions").toArray();
        for (const QJsonValue &value : saved)
            if (value.toObject().value("packageDir").toString() == folder) return true;
        return false;
    };
    const QString removedRoot = QDir(temp.path()).filePath(QStringLiteral("moved-outside-cqbb"));
    if (!check(QDir(temp.path()).relativeFilePath(collection.filePath("ambiguousOffline")).startsWith("cqbb/") &&
               QDir().rename(collection.filePath("ambiguousOffline"), removedRoot),
               QStringLiteral("move an incomplete configured package entirely outside cqbb"))) return;
    QJsonObject stale = manualItem;
    stale.insert("id", "removed-invalid");
    stale.insert("name", QStringLiteral("已移除的武顿合击"));
    stale.insert("packageDir", "wdOffline");
    stale.insert("autoDetected", true);
    stale.insert("clientExe", "");
    stale.insert("patchDir", "");
    QJsonObject current = QJsonDocument::fromJson(get(registry.configPath())).object();
    QJsonArray staleVersions = current.value("versions").toArray();
    staleVersions.prepend(stale);
    current.insert("versions", staleVersions);
    put(registry.configPath(), QJsonDocument(current).toJson());
    check(registry.reload(&error) && !findPackage("ambiguousOffline") && !hasPersistedPackage("ambiguousOffline") &&
              !hasPersistedPackage("wdOffline"),
          QStringLiteral("deleted roots are pruned from the list and JSON before empty fields can cause configuration errors"), error);
    check(findPackage("multiExeOffline") && hasPersistedPackage("multiExeOffline") &&
              !findPackage("multiExeOffline")->issues.isEmpty() && findPackage("manualOffline") &&
              findPackage("qingyunOffline") && findPackage("qingyunOffline")->id == "retained-qingyun",
          QStringLiteral("existing incomplete packages and surviving manual/custom configuration remain intact"));
    VersionRegistry restarted(temp.path());
    const QByteArray cleaned = get(registry.configPath());
    check(restarted.reload(&error) && restarted.choices() == registry.choices() && get(registry.configPath()) == cleaned,
          QStringLiteral("restart does not resurrect deleted packages or rewrite the cleaned configuration"), error);
    check(QDir().rename(removedRoot, collection.filePath("ambiguousOffline")) && registry.reload(&error) &&
              findPackage("ambiguousOffline") && hasPersistedPackage("ambiguousOffline"),
          QStringLiteral("a package copied back into cqbb is discovered again"), error);
    QProcess removedSelection;
    removedSelection.start(runner, {QStringLiteral("--deleted-selection-child")});
    const bool selectionFinished = removedSelection.waitForFinished(15000);
    const QString selectionOutput = QString::fromLocal8Bit(removedSelection.readAllStandardError());
    check(selectionFinished && removedSelection.exitCode() == 0,
          QStringLiteral("refresh clears a deleted selected version and its saved selection"), selectionOutput);
    qInfo().noquote() << selectionOutput;
}

void versionPathProfiles()
{
    QTemporaryDir temporary;
    Fixture fixture(temporary.path());
    fixture.setup();
    const QDir package(QFileInfo(fixture.patch).absolutePath());
    const QString profile = package.filePath(VersionRegistry::pathConfigurationFileName());
    const QStringList three{QStringLiteral("Config.ini"), QStringLiteral("DBServer/dbsrc.ini"), QStringLiteral("Mir200/!Setup.txt")};
    const auto writeProfile = [&](const QStringList &files) {
        put(profile, QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"files", QJsonArray::fromStringList(files)}}).toJson());
    };
    const auto reset = [&]() {
        for (const QString &file : PathReplacement::targetFiles())
            put(QDir(fixture.server).filePath(file), "Path=D:\\MirServer\\Data\\\r\n");
    };
    reset();
    writeProfile(three);
    QString error;
    if (!check(fixture.registry.reload(&error), QStringLiteral("load version-specific path profile"), error)) return;
    const VersionInfo *selected = fixture.registry.find(QStringLiteral("third"));
    check(selected && selected->pathReplacementFiles == three && selected->pathConfigurationMessage.isEmpty(),
          QStringLiteral("registry recognizes the exact configured file list"));
    auto result = PathReplacement::run(temporary.path(), *selected);
    check(result.operation.success && result.files.size() == 3 &&
              get(QDir(fixture.server).filePath(QStringLiteral("Setup.ini"))) == "Path=D:\\MirServer\\Data\\\r\n" &&
              !result.report.contains(QStringLiteral("Setup.ini")),
          QStringLiteral("three-file profile never reads or replaces the excluded Setup.ini"), result.report);
    QFile::remove(QDir(fixture.server).filePath(QStringLiteral("Setup.ini")));
    check(PathReplacement::inspect(*selected).status == 1 && PathReplacement::run(temporary.path(), *selected).operation.success,
          QStringLiteral("missing excluded Setup.ini does not affect three-file inspection or replacement"));
    writeProfile({QStringLiteral("Config.ini")});
    fixture.registry.refreshPathConfiguration(QStringLiteral("third"));
    check(fixture.registry.find(QStringLiteral("third"))->pathReplacementFiles.size() == 1,
          QStringLiteral("operation refresh reloads profile edits without changing the version ID"));
    QFile::remove(profile);
    check(fixture.registry.reload(&error), QStringLiteral("reload a missing path profile"), error);
    selected = fixture.registry.find(QStringLiteral("third"));
    check(selected && selected->pathReplacementFiles == PathReplacement::targetFiles() &&
              selected->pathConfigurationMessage.contains(QStringLiteral("未识别到路径配置文件")) && QFileInfo::exists(profile),
          QStringLiteral("missing profile uses four defaults, records a notice and creates the default JSON"));
    check(fixture.registry.reload(&error) && fixture.registry.find(QStringLiteral("third"))->pathConfigurationMessage.isEmpty(),
          QStringLiteral("existing generated profile is recognized on the next refresh"));
    const QByteArray invalid("{invalid}");
    put(profile, invalid);
    check(fixture.registry.reload(&error), QStringLiteral("invalid profile does not disable version discovery"), error);
    selected = fixture.registry.find(QStringLiteral("third"));
    check(selected && selected->pathReplacementFiles.isEmpty() && get(profile) == invalid &&
              !PathReplacement::run(temporary.path(), *selected).operation.success,
          QStringLiteral("invalid profile reports an error without replacing unrelated files or overwriting the profile"));
    writeProfile({QStringLiteral("../outside.ini")});
    check(fixture.registry.reload(&error) && fixture.registry.find(QStringLiteral("third"))->pathReplacementFiles.isEmpty(),
          QStringLiteral("profile rejects paths outside the server directory"));
    writeProfile({QStringLiteral("Config.ini"), QStringLiteral("config.INI")});
    check(fixture.registry.reload(&error) && fixture.registry.find(QStringLiteral("third"))->pathReplacementFiles.isEmpty(),
          QStringLiteral("profile rejects duplicate files under Windows filename rules"));

    const QDir offline(QDir(fixture.registry.collectionDir()).filePath(QStringLiteral("newOffline")));
    put(offline.filePath(QStringLiteral("MirServer/GameCenter.exe")), "fixture");
    put(offline.filePath(QStringLiteral("PSERVER/登录器远程配置服务器.exe")), "fixture");
    put(offline.filePath(QStringLiteral("新增合击补丁/新增合击.exe")), "fixture");
    const QString newProfile = offline.filePath(VersionRegistry::pathConfigurationFileName());
    put(newProfile, QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"files", QJsonArray::fromStringList(three)}}).toJson());
    check(fixture.registry.reload(&error), QStringLiteral("discover a new Offline version with its own profile"), error);
    bool recognized = false;
    for (const QVariant &choice : fixture.registry.choices()) {
        const auto *version = fixture.registry.find(choice.toMap().value("id").toString());
        if (version && version->package == offline.absolutePath()) recognized = version->pathReplacementFiles == three;
    }
    check(recognized, QStringLiteral("new automatic discovery recognizes the bundled three-file profile"));
}

QString backupSetup(const QString &root)
{
    return QStringLiteral("[Setup]\r\nIDDBDir=%1\\LoginSrv\\IdDB\\\r\nFDBDir=%1\\DBServer\\FDB\\\r\n"
        "GuildDir=%1\\Mir200\\GuildBase\\\r\nBackupDir=%1\\备份\\\r\n"
        "DataDir=%1\\Mir200\\Envir\\QuestDiary\\数据文件\\\r\nBigBagDir=%1\\LogServer\\BaseDir\\\r\n"
        "SabukDir=%1\\Mir200\\Castle\\\r\nOtherSourceDir1=%1\\Mir200\\Envir\\Market_SellOff\\\r\n"
        "OtherSourceDir2=%1\\Mir200\\Envir\\UserData\\\r\nBakTime=8:30:00\r\n"
        "Winrar=C:\\Program Files\\WinRAR\\\r\nUseWinrar=1\r\n").arg(root);
}

void customSetupPaths()
{
    QTemporaryDir temporary;
    Fixture fixture(temporary.path());
    fixture.setup();
    QString error;
    if (!check(fixture.registry.reload(&error), QStringLiteral("load custom Setup.ini fixture"), error)) return;
    VersionInfo version = *fixture.registry.find(QStringLiteral("third"));
    version.pathReplacementFiles = QStringList{QStringLiteral("Setup.ini")};
    const QDir server(version.serverDir);
    const QString setup = server.filePath(QStringLiteral("Setup.ini"));
    const QString native = QDir::toNativeSeparators(version.serverDir);
    for (const QString &oldRoot : {QStringLiteral("F:\\2-7-180复古金币版"),
             QStringLiteral("E:\\旧版本 [测试](一)+"), QStringLiteral("\\\\host\\share\\旧版本")}) {
        const QString guards = QStringLiteral(";IDDBDir=%1\\LoginSrv\\IdDB\\\r\n"
            "Unknown=%1\\Mir200\\Keep\\\r\n[Other]\r\nIDDBDir=%1\\LoginSrv\\IdDB\\\r\n").arg(oldRoot);
        const QString before = backupSetup(oldRoot) + guards;
        const QString expected = backupSetup(native) + guards;
        for (const QByteArray &encoding : {QByteArray("GB18030"), QByteArray("UTF-8"), QByteArray("UTF-16LE")}) {
            auto *codec = QTextCodec::codecForName(encoding);
            const QByteArray bom = encoding == "UTF-8" ? QByteArray::fromHex("efbbbf")
                : encoding == "UTF-16LE" ? QByteArray::fromHex("fffe") : QByteArray();
            const auto encode = [&](const QString &value) {
                QTextCodec::ConverterState state(QTextCodec::IgnoreHeader);
                return bom + codec->fromUnicode(value.constData(), value.size(), &state);
            };
            put(setup, encode(before));
            put(server.filePath(QStringLiteral("Config.ini")), encode(before));
            const auto inspection = PathReplacement::inspect(version);
            check(inspection.status == 2 && inspection.files.first().toMap().value("replacements").toInt() == 9,
                  QStringLiteral("detect all nine custom-root backup paths: ") + encoding, inspection.message);
            const auto result = PathReplacement::run(fixture.root.absolutePath(), version);
            check(result.operation.success && get(setup) == encode(expected) &&
                      get(server.filePath(QStringLiteral("Config.ini"))) == encode(before),
                  QStringLiteral("preserve encoding, suffixes, CRLF, tools, other keys/sections and excluded files: ") + encoding,
                  result.report);
            const QByteArray updated = get(setup);
            check(PathReplacement::inspect(version).status == 1 &&
                      PathReplacement::run(fixture.root.absolutePath(), version).operation.success && get(setup) == updated,
                  QStringLiteral("custom-root replacement is idempotent"));
        }
    }
    const QString oldRoot = QStringLiteral("F:\\2-7-180复古金币版");
    QString before = backupSetup(oldRoot);
    before.replace(oldRoot + QStringLiteral("\\备份\\"), QStringLiteral("G:\\独立备份\\"));
    QString expected = backupSetup(native);
    expected.replace(native + QStringLiteral("\\备份\\"), QStringLiteral("G:\\独立备份\\"));
    auto *gb = QTextCodec::codecForName("GB18030");
    put(setup, gb->fromUnicode(before));
    check(PathReplacement::run(fixture.root.absolutePath(), version).operation.success && get(setup) == gb->fromUnicode(expected),
          QStringLiteral("independent backup destination remains unchanged"));
    version.pathReplacementFiles = QStringList{QStringLiteral("Config.ini")};
    put(server.filePath(QStringLiteral("Config.ini")), gb->fromUnicode(before));
    check(!PathReplacement::run(fixture.root.absolutePath(), version).operation.success &&
              get(server.filePath(QStringLiteral("Config.ini"))) == gb->fromUnicode(before),
          QStringLiteral("Setup.ini root inference never changes other configuration formats"));
    version.pathReplacementFiles = QStringList{QStringLiteral("Setup.ini")};
    put(setup, "[Setup]\r\nWinrar=C:\\Program Files\\WinRAR\\\r\n");
    check(!PathReplacement::run(fixture.root.absolutePath(), version).operation.success,
          QStringLiteral("a tool-only file is not misreported as valid server paths"));
}

void independentPaths()
{
    QTemporaryDir temp;
    Fixture fixture(temp.path());
    fixture.setup();
    QString error;
    if (!check(fixture.registry.reload(&error), QStringLiteral("load independent path fixture"), error)) return;
    const auto *version = fixture.registry.find(QStringLiteral("third"));
    if (!version) return;
    const QDir server(fixture.server);
    const QStringList files = PathReplacement::targetFiles();
    const QByteArray before("Path=D:\\MirServer\\Data\\\r\n");
    const QByteArray after = QTextCodec::codecForName("GB18030")->fromUnicode(
        QStringLiteral("Path=%1\\Data\\\r\n").arg(QDir::toNativeSeparators(fixture.server)));
    const auto reset = [&]() { for (const QString &file : files) put(server.filePath(file), before); };
    for (int missing = 0; missing < 16; ++missing) {
        reset();
        for (int i = 0; i < files.size(); ++i)
            if (missing & (1 << i)) QFile::remove(server.filePath(files.at(i)));
        const auto result = PathReplacement::run(fixture.root.absolutePath(), *version);
        bool correct = result.files.size() == 4 && result.operation.success == (missing == 0);
        for (int i = 0; i < files.size(); ++i) {
            const bool absent = (missing & (1 << i)) != 0;
            correct = correct && result.files.at(i).toMap().value("status").toInt() == (absent ? 3 : 2) &&
                (absent ? !QFileInfo::exists(server.filePath(files.at(i))) : get(server.filePath(files.at(i))) == after);
        }
        check(correct, QStringLiteral("independent replacement handles missing-file combination %1").arg(missing), result.report);
    }
#ifdef Q_OS_WIN
    for (int locked = 0; locked < files.size(); ++locked) {
        reset();
        const QString path = QDir::toNativeSeparators(server.filePath(files.at(locked)));
        const HANDLE held = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ, FILE_SHARE_READ,
                                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (!check(held != INVALID_HANDLE_VALUE, QStringLiteral("hold file against writes: ") + files.at(locked))) continue;
        const auto result = PathReplacement::run(fixture.root.absolutePath(), *version);
        bool correct = !result.operation.success && result.files.size() == 4;
        for (int i = 0; i < files.size(); ++i)
            correct = correct && get(server.filePath(files.at(i))) == (i == locked ? before : after) &&
                result.files.at(i).toMap().value("status").toInt() == (i == locked ? 3 : 2);
        CloseHandle(held);
        check(correct, QStringLiteral("write failure stays isolated to ") + files.at(locked), result.report);
    }
#endif
    reset();
    put(server.filePath(files.at(1)), "NoPath=1\r\n");
    auto result = PathReplacement::run(fixture.root.absolutePath(), *version);
    check(!result.operation.success && get(server.filePath(files.at(1))) == "NoPath=1\r\n" &&
              get(server.filePath(files.at(0))) == after && get(server.filePath(files.at(2))) == after &&
              get(server.filePath(files.at(3))) == after,
          QStringLiteral("unrecognized content does not block valid files"), result.report);
    reset();
    put(server.filePath(files.at(1)), QByteArray::fromHex("efbbbfff"));
    result = PathReplacement::run(fixture.root.absolutePath(), *version);
    check(!result.operation.success && get(server.filePath(files.at(1))) == QByteArray::fromHex("efbbbfff") &&
              get(server.filePath(files.at(0))) == after && get(server.filePath(files.at(2))) == after &&
              get(server.filePath(files.at(3))) == after,
          QStringLiteral("invalid source encoding stays unchanged while valid files succeed"), result.report);

    reset();
    const QDir data(fixture.root.filePath(QStringLiteral("PathBackups/third")));
    const QString pending = data.filePath(QStringLiteral("Pending/Config.ini.json"));
    const QString id = QStringLiteral("7892a71b-9aec-47d2-a3db-7ab3d16e178e");
    put(data.filePath(id + QStringLiteral("/Original/Config.ini")), before);
    put(data.filePath(id + QStringLiteral("/Updated/Config.ini")), after);
    put(pending, QJsonDocument(QJsonObject{{"id", id}, {"serverDir", QDir::toNativeSeparators(fixture.server)},
                                          {"files", QJsonArray{QStringLiteral("Config.ini")}}}).toJson());
    put(server.filePath(files.at(1)), after);
    result = PathReplacement::run(fixture.root.absolutePath(), *version);
    check(result.operation.success && get(server.filePath(files.at(1))) == after && !QFileInfo::exists(pending),
          QStringLiteral("interrupted single-file transaction is recovered and retried"), result.report);
    reset();
    put(pending, "invalid journal");
    result = PathReplacement::run(fixture.root.absolutePath(), *version);
    check(!result.operation.success && get(server.filePath(files.at(1))) == before &&
              get(server.filePath(files.at(0))) == after && get(server.filePath(files.at(2))) == after &&
              get(server.filePath(files.at(3))) == after && QFileInfo::exists(pending),
          QStringLiteral("unrecoverable file journal does not block other files"), result.report);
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
    const int configuredCount = QJsonDocument::fromJson(get(f.registry.configPath())).object()
        .value(QStringLiteral("versions")).toArray().size();
    if (!check(version && !f.registry.find(QStringLiteral("cuican")) &&
                   f.registry.choices().size() == configuredCount + 1,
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
    const QString native = QDir::toNativeSeparators(f.server);
    const QByteArray expected = gb->fromUnicode(QStringLiteral("路径=%1\\数据\r\n另一个=%1/map\r\n旁边=%1\\keep\r\n").arg(native));
    auto replaced = PathReplacement::run(f.root.absolutePath(), *version);
    check(!replaced.operation.success && get(config) == expected && replaced.files.size() == 4 &&
              replaced.files.at(1).toMap().value("status").toInt() == 2 &&
              replaced.files.at(3).toMap().value("status").toInt() == 3 && replaced.report.contains(QStringLiteral("部分成功")),
          QStringLiteral("missing file is reported while other files are independently replaced"), replaced.report);
    put(config, input);
    put(setup, QByteArray::fromHex("efbbbf") + QStringLiteral("路径=D:\\MirServer\\地图\r\n").toUtf8());
    put(db, "DB=D:\\MirServer\\DBServer\r\n");
    put(mir, "TEST=D:\\MirServer\\Mir200\r\n");
#ifdef Q_OS_WIN
    const QString nativeConfig = QDir::toNativeSeparators(config);
    const HANDLE lockedConfig = CreateFileW(reinterpret_cast<LPCWSTR>(nativeConfig.utf16()), GENERIC_READ,
                                           FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(lockedConfig != INVALID_HANDLE_VALUE, QStringLiteral("lock middle configuration file against writes"));
    if (lockedConfig != INVALID_HANDLE_VALUE) {
        replaced = PathReplacement::run(f.root.absolutePath(), *version);
        check(!replaced.operation.success && get(config) == input &&
                  replaced.files.at(0).toMap().value("status").toInt() == 2 &&
                  replaced.files.at(1).toMap().value("status").toInt() == 3 &&
                  replaced.files.at(2).toMap().value("status").toInt() == 2 &&
                  replaced.files.at(3).toMap().value("status").toInt() == 2 &&
                  get(db).contains(gb->fromUnicode(native)) && get(mir).contains(gb->fromUnicode(native)),
              QStringLiteral("locked middle file preserves earlier successes and does not block later files"), replaced.report);
        CloseHandle(lockedConfig);
    }
#endif
    put(config, input);
    put(setup, QByteArray::fromHex("efbbbf") + QStringLiteral("路径=D:\\MirServer\\地图\r\n").toUtf8());
    put(db, "DB=D:\\MirServer\\DBServer\r\n");
    put(mir, "TEST=D:\\MirServer\\Mir200\r\n");
    replaced = PathReplacement::run(f.root.absolutePath(), *version);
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

void waitVersionSelection(GameController &controller)
{
    QElapsedTimer clock;
    clock.start();
    while (controller.busy() && clock.elapsed() < 30000)
        QTest::qWait(20);
    check(!controller.busy(), QStringLiteral("version preparation completes"), controller.versionSelectionMessage());
}

bool reportIsSynchronized(QQuickItem *report, const GameController &controller)
{
    auto *document = qvariant_cast<QQuickTextDocument *>(report->property("textDocument"));
    QTextDocument expected;
    expected.setHtml(controller.pathReportHtml());
    return document && report->property("textFormat").toInt() == Qt::RichText &&
        document->textDocument()->toPlainText() == expected.toPlainText();
}

void summaryLaunchFeedback(GameController &controller, QQuickWindow *window)
{
    const QSize originalSize = window->size();
    for (const QSize &size : {QSize(1408, 792), QSize(650, 400), QSize(1024, 600)}) {
        window->resize(size);
        QTest::qWait(80);
        auto *summary = findItem(window->contentItem(), QStringLiteral("versionSelectionIndicator"));
        auto *summaryText = summary ? findItem(summary, QStringLiteral("statusText")) : nullptr;
        bool compact = summaryText && summaryText->property("lineCount").toInt() == 1 && summaryText->height() <= summary->height() &&
            summary->property("statusMessage").toString() == (controller.versionSelectionStatus() == 2
                ? QStringLiteral("路径替换成功") : QStringLiteral("存在路径替换失败"));
        for (int i = 0; i < controller.pathResults().size(); ++i) {
            auto *row = findItem(window->contentItem(), QStringLiteral("launchPathFileResult%1").arg(i));
            compact = compact && !row;
        }
        check(compact, QStringLiteral("launch page shows only a one-line summary at %1x%2").arg(size.width()).arg(size.height()));
    }
    window->resize(originalSize);
}

void navigationSettings(GameController &controller, QQuickWindow *window, const QString &settingsPath)
{
    const QStringList ids{QStringLiteral("game"), QStringLiteral("environment"), QStringLiteral("patch"),
                          QStringLiteral("paths"), QStringLiteral("dummy")};
    const QStringList pageNames{QStringLiteral("gameStartPage"), QStringLiteral("serverIdInstallPage"),
        QStringLiteral("patchManagementPage"), QStringLiteral("pathReplacementPage"), QStringLiteral("dummyConfigPage")};
    check(controller.visibleNavigationPages() == QStringList{ids.at(0), ids.at(1), ids.at(3)},
          QStringLiteral("default navigation shows game, environment and paths"));
    auto *bar = findItem(window->contentItem(), QStringLiteral("navigationBar"));
    auto *popup = window->findChild<QObject *>(QStringLiteral("settingsPopup"));
    if (!check(bar && popup, QStringLiteral("find configurable navigation and settings"))) return;

    QMetaObject::invokeMethod(popup, "open");
    QTest::qWait(180);
    // 设置项增加后先滚动到目标控件，再验证真实点击，避免点击视口外的位置。
    const auto revealCheck = [&](QQuickItem *control) {
        auto *scroll = findItem(window->contentItem(), QStringLiteral("settingsScroll"));
        auto *flickable = scroll ? qobject_cast<QQuickItem *>(scroll->property("contentItem").value<QObject *>()) : nullptr;
        if (!control || !flickable) return;
        const qreal current = flickable->property("contentY").toReal();
        const qreal maximum = qMax<qreal>(0, flickable->property("contentHeight").toReal() - flickable->height());
        flickable->setProperty("contentY", qBound<qreal>(0, current + control->mapToItem(flickable, QPointF()).y() - 20, maximum));
        QTest::qWait(30);
    };
    bool checkboxesMatch = true;
    for (int i = 0; i < ids.size(); ++i) {
        auto *control = findItem(window->contentItem(), QStringLiteral("navigationCheck_") + ids.at(i));
        checkboxesMatch = checkboxesMatch && control &&
            control->property("checked").toBool() == controller.visibleNavigationPages().contains(ids.at(i));
    }
    check(checkboxesMatch, QStringLiteral("all five navigation checkboxes reflect defaults"));
    auto *patchCheck = findItem(window->contentItem(), QStringLiteral("navigationCheck_patch"));
    if (patchCheck) {
        revealCheck(patchCheck);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
            patchCheck->mapToScene(QPointF(patchCheck->width() / 2, patchCheck->height() / 2)).toPoint());
        QTest::qWait(50);
        GameController restored;
        check(controller.visibleNavigationPages().contains(ids.at(2)) &&
                  restored.visibleNavigationPages() == controller.visibleNavigationPages(),
              QStringLiteral("clicking navigation checkbox updates and persists the preference"));
        controller.setNavigationPageVisible(ids.at(2), false);
        QTest::qWait(50);
        check(!patchCheck->property("checked").toBool(), QStringLiteral("navigation checkbox remains bound after external changes"));
    }
    bool checkboxClicksMatch = true;
    for (const QString &id : ids) {
        auto *control = findItem(window->contentItem(), QStringLiteral("navigationCheck_") + id);
        if (!control) {
            checkboxClicksMatch = false;
            continue;
        }
        const bool previous = controller.visibleNavigationPages().contains(id);
        revealCheck(control);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
            control->mapToScene(QPointF(control->width() / 2, control->height() / 2)).toPoint());
        QTest::qWait(30);
        checkboxClicksMatch = checkboxClicksMatch && controller.visibleNavigationPages().contains(id) == !previous &&
            control->property("checked").toBool() == !previous;
    }
    check(checkboxClicksMatch, QStringLiteral("each of the five settings checkboxes updates its own navigation page"));
    const QSize normalSize = window->size();
    window->resize(650, 400);
    QTest::qWait(100);
    auto *scroll = findItem(window->contentItem(), QStringLiteral("settingsScroll"));
    check(popup->property("height").toReal() <= 368 && scroll &&
              scroll->property("contentHeight").toReal() > scroll->property("availableHeight").toReal(),
          QStringLiteral("settings fits the minimum window and scrolls to all navigation choices"));
    window->resize(normalSize);
    auto *settingsContent = scroll ? scroll->property("contentItem").value<QObject *>() : nullptr;
    if (settingsContent) settingsContent->setProperty("contentY", 0);
    QMetaObject::invokeMethod(popup, "close");
    QTest::qWait(100);

    // 覆盖全部勾选组合，检查压缩后的导航顺序、真实点击和固定页面映射。
    for (int mask = 0; mask < 32; ++mask) {
        QStringList expected;
        for (int i = 0; i < ids.size(); ++i) {
            const bool enabled = (mask & (1 << i)) != 0;
            controller.setNavigationPageVisible(ids.at(i), enabled);
            if (enabled) expected.append(ids.at(i));
        }
        QTest::qWait(30);
        bool matched = controller.visibleNavigationPages() == expected && bar->property("count").toInt() == expected.size();
        int visibleIndex = 0;
        qreal previousRight = -1;
        for (int i = 0; i < ids.size(); ++i) {
            auto *tab = findItem(window->contentItem(), QStringLiteral("navigationTab%1").arg(i));
            const bool enabled = expected.contains(ids.at(i));
            matched = matched && (enabled ? tab && tab->isVisible() : !tab);
            if (!enabled || !tab) continue;
            const qreal left = tab->mapToScene(QPointF()).x();
            if (previousRight >= 0)
                matched = matched && qAbs(left - previousRight - window->property("tabSpacing").toReal()) < 2;
            previousRight = left + tab->width();
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                tab->mapToScene(QPointF(tab->width() / 2, tab->height() / 2)).toPoint());
            QTest::qWait(15);
            matched = matched && window->property("currentPage").toInt() == i &&
                bar->property("currentIndex").toInt() == visibleIndex && tab->property("checked").toBool();
            for (int j = 0; j < pageNames.size(); ++j) {
                auto *page = findItem(window->contentItem(), pageNames.at(j));
                matched = matched && page && page->isVisible() == (j == i);
            }
            ++visibleIndex;
        }
        auto *empty = findItem(window->contentItem(), QStringLiteral("emptyNavigationMessage"));
        matched = matched && empty && empty->isVisible() == expected.isEmpty();
        if (expected.isEmpty()) {
            matched = matched && window->property("currentPage").toInt() == -1;
            for (const QString &name : pageNames) {
                auto *page = findItem(window->contentItem(), name);
                matched = matched && page && !page->isVisible();
            }
        }
        check(matched, QStringLiteral("navigation subset %1 has compact ordering and correct page mapping").arg(mask),
              QStringLiteral("page=%1, count=%2, tab=%3, empty=%4").arg(window->property("currentPage").toInt())
                  .arg(bar->property("count").toInt()).arg(bar->property("currentIndex").toInt())
                  .arg(empty && empty->isVisible()));
        if (mask == 0 || mask == 11 || mask == 29) {
            QProcess restarted;
            restarted.start(QCoreApplication::applicationFilePath(),
                {QStringLiteral("--navigation-settings-child"), settingsPath, expected.join(QLatin1Char(','))});
            check(restarted.waitForFinished(15000) && restarted.exitCode() == 0,
                  QStringLiteral("navigation subset %1 survives a separate process restart").arg(mask),
                  QString::fromLocal8Bit(restarted.readAllStandardError()));
        }
    }
    window->setProperty("currentPage", 3);
    controller.setNavigationPageVisible(QStringLiteral("environment"), false);
    QTest::qWait(30);
    check(window->property("currentPage").toInt() == 3 && bar->property("currentIndex").toInt() == 2,
          QStringLiteral("hiding an earlier item preserves the active page and adjusts its tab index"),
          QStringLiteral("page=%1, tab=%2").arg(window->property("currentPage").toInt()).arg(bar->property("currentIndex").toInt()));
    controller.setNavigationPageVisible(QStringLiteral("paths"), false);
    QTest::qWait(30);
    check(window->property("currentPage").toInt() == 0 && bar->property("currentIndex").toInt() == 0,
          QStringLiteral("hiding the active page switches to the first remaining page"),
          QStringLiteral("page=%1, tab=%2").arg(window->property("currentPage").toInt()).arg(bar->property("currentIndex").toInt()));
    for (const QString &id : ids) controller.setNavigationPageVisible(id, true);
    QTest::qWait(50);
    auto *first = findItem(window->contentItem(), QStringLiteral("navigationTab0"));
    if (first) {
        first->forceActiveFocus();
        window->setProperty("currentPage", 0);
        QTest::keyClick(window, Qt::Key_Right);
        QTest::qWait(30);
        check(window->property("currentPage").toInt() == 1 && bar->property("currentIndex").toInt() == 1,
              QStringLiteral("keyboard navigation also opens the matching page"));
    }
}

void ui(GameController &controller, bool launchButtonsOnly, const QString &settingsPath)
{
    // 通用页面验收不进入首次使用引导，引导由独立分支验证。
    controller.usageGuide()->setProperty("enabled", false);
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
    navigationSettings(controller, window, settingsPath);
    const QStringList pageTitles{QStringLiteral("启动游戏"), QStringLiteral("环境安装"), QStringLiteral("客户端补丁"),
                                 QStringLiteral("路径替换功能"), QStringLiteral("假人配置")};
    const QStringList pageNames{QStringLiteral("gameStartPage"), QStringLiteral("serverIdInstallPage"),
        QStringLiteral("patchManagementPage"), QStringLiteral("pathReplacementPage"), QStringLiteral("dummyConfigPage")};
    for (int index = 0; index < pageTitles.size(); ++index) {
        auto *tab = findItem(window->contentItem(), QStringLiteral("navigationTab%1").arg(index));
        if (!check(tab && tab->property("text").toString() == pageTitles.at(index),
                   QStringLiteral("navigation order: ") + pageTitles.at(index))) continue;
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
            tab->mapToScene(QPointF(tab->width() / 2, tab->height() / 2)).toPoint());
        QTest::qWait(50);
        bool matched = window->property("currentPage").toInt() == index;
        for (int pageIndex = 0; pageIndex < pageNames.size(); ++pageIndex) {
            auto *page = findItem(window->contentItem(), pageNames.at(pageIndex));
            matched = matched && page && page->isVisible() == (pageIndex == index);
        }
        check(matched, QStringLiteral("navigation opens only its matching page: ") + pageTitles.at(index));
    }
    check(!findItem(window->contentItem(), QStringLiteral("navigationTab5")) &&
              !findItem(window->contentItem(), QStringLiteral("startVersionClient")) &&
              !QFile::exists(QStringLiteral(":/VersionClientPage.qml")),
          QStringLiteral("redundant version launch page and its resource are removed"));
    check(!findItem(window->contentItem(), QStringLiteral("testGameCenterConfiguration")),
          QStringLiteral("manual automatic-configuration button is removed"));
    window->setProperty("currentPage", 0);
    QTest::qWait(50);
    auto *settingsButton = findItem(window->contentItem(), QStringLiteral("settingsButton"));
    auto *minimizeButton = findItem(window->contentItem(), QStringLiteral("minimizeButton"));
    auto *settingsPopup = window->findChild<QObject *>(QStringLiteral("settingsPopup"));
    if (check(settingsButton && minimizeButton && settingsPopup, QStringLiteral("find title-bar settings and popup"))) {
        check(settingsButton->mapToScene(QPointF(settingsButton->width(), 0)).x() < minimizeButton->mapToScene(QPointF()).x(),
              QStringLiteral("gear sits left of minimize with a gap"));
        const QImage beforePopup = window->grabWindow();
        const QPoint center = settingsButton->mapToScene(QPointF(settingsButton->width() / 2, settingsButton->height() / 2)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
        QTest::qWait(180);
        check(settingsPopup->property("visible").toBool() && !settingsPopup->property("dim").toBool(),
              QStringLiteral("settings opens without a dim overlay"));
        const QImage afterPopup = window->grabWindow();
        if (check(!beforePopup.isNull() && beforePopup.size() == afterPopup.size(), QStringLiteral("capture popup background"))) {
            const QPoint sample(beforePopup.width() / 2, beforePopup.height() - 8);
            check(beforePopup.pixel(sample) == afterPopup.pixel(sample), QStringLiteral("popup does not darken the background"));
        }
        auto *checkBox = window->findChild<QQuickItem *>(QStringLiteral("autoConfigureGameCenterCheck"));
        if (check(checkBox, QStringLiteral("find persistent automatic-configuration checkbox"))) {
            const bool previous = controller.autoConfigureGameCenter();
            const QPoint checkCenter = checkBox->mapToScene(QPointF(checkBox->width() / 2, checkBox->height() / 2)).toPoint();
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, checkCenter);
            QTest::qWait(50);
            GameController restored;
            check(controller.autoConfigureGameCenter() == !previous && restored.autoConfigureGameCenter() == !previous,
                  QStringLiteral("checkbox saves its preference immediately"));
            controller.setAutoConfigureGameCenter(previous);
            QTest::qWait(50);
            check(checkBox->property("checked").toBool() == previous,
                  QStringLiteral("checkbox stays bound to the persisted preference"));
            checkBox->setProperty("checked", !previous);
            QTest::qWait(50);
            check(controller.autoConfigureGameCenter() == !previous,
                  QStringLiteral("accessibility checkbox changes also save the preference"));
            controller.setAutoConfigureGameCenter(previous);
        }
        QMetaObject::invokeMethod(settingsPopup, "close");
        QTest::qWait(100);
    }
    QSignalSpy result(&controller, &GameController::operationFinished);
    auto *dialog = window->findChild<QObject *>(QStringLiteral("resultDialog"));
    const QList<QPair<QString, QString>> launchButtons = {
        {QStringLiteral("startServer"), QStringLiteral("启动服务端")},
        {QStringLiteral("stopServer"), QStringLiteral("关闭服务端")},
        {QStringLiteral("startClient"), QStringLiteral("启动客户端")},
        {QStringLiteral("stopClient"), QStringLiteral("关闭客户端")}
    };
    check(!findItem(window->contentItem(), QStringLiteral("startRemote")),
          QStringLiteral("standalone remote launcher button is removed"));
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
        check(dialog && !dialog->property("visible").toBool(), QStringLiteral("failed launch action does not open a modal dialog"));
        if (dialog)
            QMetaObject::invokeMethod(dialog, "close");
        QTest::qWait(150);
    }
    if (launchButtonsOnly) {
        auto *patchTab = findItem(window->contentItem(), QStringLiteral("navigationTab2"));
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
        auto *environmentTab = findItem(window->contentItem(), QStringLiteral("navigationTab1"));
        if (check(environmentTab, QStringLiteral("find environment tab"))) {
            const QPoint center = environmentTab->mapToScene(QPointF(environmentTab->width() / 2, environmentTab->height() / 2)).toPoint();
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
            QTest::qWait(150);
            auto *scroll = window->findChild<QObject *>(QStringLiteral("serverIdPageScroll"));
            auto *transcriptView = window->findChild<QQuickItem *>(QStringLiteral("serverIdTranscriptView"));
            auto *transcript = window->findChild<QObject *>(QStringLiteral("serverIdTranscript"));
            if (check(scroll && transcriptView && transcript && window->property("currentPage").toInt() == 1,
                      QStringLiteral("environment page exposes its scrollable transcript"))) {
                transcript->setProperty("text", QStringLiteral("Line of service output\n").repeated(300));
                for (const QSize &size : {QSize(1440, 900), QSize(650, 400), QSize(1024, 650)}) {
                    window->resize(size);
                    QTest::qWait(100);
                    check(transcriptView->height() >= 140 &&
                          scroll->property("contentHeight").toReal() >= transcriptView->y() + transcriptView->height(),
                          QStringLiteral("environment layout keeps the transcript reachable after resizing"));
                    check(transcript->property("contentHeight").toReal() > transcriptView->height(),
                          QStringLiteral("long service output scrolls inside its viewport"));
                }
            }
        }
        check(warnings.isEmpty(), QStringLiteral("no QML runtime warnings"), warnings.join(QLatin1Char('\n')));
        return;
    }
    auto *tab = findItem(window->contentItem(), QStringLiteral("navigationTab3"));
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
    check(window->property("currentPage").toInt() == 3 && button->isVisible(), QStringLiteral("navigate to 路径替换功能"));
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
    waitVersionSelection(controller);
    check(controller.selectedVersion() == QStringLiteral("璀璨合击") &&
              controller.gameCenterDir().contains(QStringLiteral("璀璨服务端")),
          QStringLiteral("version selector updates real service directory"));
    QMetaObject::invokeMethod(box, "activated", Q_ARG(int, 2));
    waitVersionSelection(controller);
    check(controller.selectedVersion() == QStringLiteral("情怀合击") &&
              controller.gameCenterDir().contains(QStringLiteral("情怀服务端")),
          QStringLiteral("switch updates server and launch targets"));
    check(controller.pathStatus() == 1 && controller.versionSelectionStatus() == 2 &&
              detected->property("text").toString().contains(controller.gameCenterDir()) &&
              status->property("statusMessage").toString().contains(QStringLiteral("不需要替换")),
          QStringLiteral("selecting a version automatically configures its paths"));
    result.clear();
    QMetaObject::invokeMethod(button, "clicked");
    check(result.wait(15000) && result.last().at(0).toBool() &&
              report->property("text").toString().contains(QStringLiteral("Config.ini")),
          QStringLiteral("path action renders the verified report in UI"), controller.pathReport());
    check(controller.pathStatus() == 1 && status->property("statusMessage").toString().contains(QStringLiteral("不需要替换")),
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
    const int cleanupResult = VersionPackageCleaner::runHelper(args);
    if (cleanupResult >= 0) return cleanupResult;
    if (mode == QStringLiteral("--version-switch-fixture")) {
        QTemporaryDir temporary(QDir::temp().filePath(QStringLiteral("AutoPy 版本切换 [测试]-XXXXXX")));
        VersionRegistry registry(temporary.path());
        QJsonArray versions;
        const QByteArray fixture = get(args.value(2));
        const QByteArray runnerBinary = get(app.applicationFilePath());
        for (const QString &id : {QStringLiteral("alpha"), QStringLiteral("beta")}) {
            const QString packageName = id + QStringLiteral("Offline");
            const QDir package(QDir(registry.collectionDir()).filePath(packageName));
            const QDir server(package.filePath(QStringLiteral("MirServer")));
            put(server.filePath(QStringLiteral("GameCenter.exe")), fixture);
            put(server.filePath(QStringLiteral("Mir200/M2Server.exe")), fixture);
            put(server.filePath(QStringLiteral("fixture-mode.txt")), "success");
            put(package.filePath(QStringLiteral("补丁/AutoPyProcessFixture.exe")), runnerBinary);
            put(package.filePath(QStringLiteral("补丁/bluem2_client.dat")), "fixture module");
            put(package.filePath(QStringLiteral("PSERVER/AutoPyProcessFixture.exe")), runnerBinary);
            for (const QString &file : PathReplacement::targetFiles())
                put(server.filePath(file), QTextCodec::codecForName("GB18030")->fromUnicode(
                    QStringLiteral("[GameConf]\r\nGameDirectory=%1\\\r\nPath=%1\\Data\\\r\n").arg(QDir::toNativeSeparators(server.absolutePath()))));
            versions.append(QJsonObject{{"id", id}, {"name", id}, {"enabled", true}, {"packageDir", packageName},
                {"serverDir", "MirServer"}, {"serverExe", "GameCenter.exe"}, {"patchDir", QStringLiteral("补丁")},
                {"remoteLauncher", "PSERVER/AutoPyProcessFixture.exe"}, {"clientExe", "AutoPyProcessFixture.exe"}});
        }
        put(registry.configPath(), QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"versions", versions}}).toJson());
        put(QDir(registry.clientDir()).filePath(QStringLiteral("Data/Public.wzl")), "shared data");
        put(QDir(registry.clientDir()).filePath(QStringLiteral("Map/0.map")), "shared map");
        const QString runner = QDir(temporary.path()).filePath(QStringLiteral("AutoPyIntegration.exe"));
        put(runner, runnerBinary);
        QProcess child;
        child.start(runner, {QStringLiteral("--version-switch-child")});
        const bool finished = child.waitForFinished(360000);
        const QString output = QString::fromUtf8(child.readAllStandardError());
        qInfo().noquote() << output;
        check(finished && child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
              QStringLiteral("cross-version startup and shutdown failure isolation in dedicated fixtures"), output);
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--version-switch-child")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                          QDir(app.applicationDirPath()).filePath(QStringLiteral("test-settings")));
        GameController controller;
        VersionRegistry registry(app.applicationDirPath());
        QString error;
        if (!check(registry.reload(&error), QStringLiteral("load two switch fixtures"), error)) return 1;
        const VersionInfo first = *registry.find(QStringLiteral("alpha"));
        const VersionInfo second = *registry.find(QStringLiteral("beta"));
        ProcessLauncher process;
        RemoteLauncherManager remote(process);
        const auto run = [&](const std::function<void(std::function<void(const OperationResult &)>)> &action) {
            bool completed = false;
            OperationResult result;
            action([&](const OperationResult &value) { result = value; completed = true; });
            QElapsedTimer elapsed;
            elapsed.start();
            while (!completed && elapsed.elapsed() < 45000) QTest::qWait(20);
            return result;
        };
        const auto cleanup = qScopeGuard([&] {
            // 仅清理这个临时目录中的测试进程，真实服务端与客户端不参与清理。
            for (const auto &version : {first, second}) {
                for (const QString &directory : {version.serverDir, VersionClientLauncher::directory(version), QFileInfo(version.remoteLauncher).absolutePath()})
                    run([&](const auto &done) { remote.stop(directory, true, done); });
            }
        });
        const auto select = [&](const QString &id) {
            for (int i = 1; i < controller.versions().size(); ++i) {
                if (controller.versions().at(i).toMap().value(QStringLiteral("id")).toString() == id) {
                    controller.selectVersion(i);
                    waitVersionSelection(controller);
                    return;
                }
            }
            check(false, QStringLiteral("find switch target ") + id);
        };
        const auto serverAlive = [&](const VersionInfo &version) {
            QString issue;
            const bool alive = VersionRuntimeInspector::serverRunning(version, &issue);
            check(issue.isEmpty(), QStringLiteral("inspect fixture server path"), issue);
            return alive;
        };
        const QString unrelatedPath = QDir(app.applicationDirPath()).filePath(QStringLiteral("unrelated/AutoPyProcessFixture.exe"));
        put(unrelatedPath, get(app.applicationFilePath()));
        QProcess unrelated;
        unrelated.start(unrelatedPath, QStringList{});
        check(unrelated.waitForStarted(), QStringLiteral("start an unrelated same-name client"));
        const auto cleanupUnrelated = qScopeGuard([&] { unrelated.kill(); unrelated.waitForFinished(5000); });
        select(first.id);
        waitAction(controller, QStringLiteral("startGameCenter"));
        waitAction(controller, QStringLiteral("startClient"));
        check(serverAlive(first) && VersionRuntimeInspector::clientState(first).running(),
              QStringLiteral("normal startup works without another running version"));
        select(second.id);
        check(serverAlive(first) && VersionRuntimeInspector::clientState(first).running(),
              QStringLiteral("selecting another version alone leaves existing processes running"));
        waitAction(controller, QStringLiteral("startGameCenter"));
        check(!serverAlive(first) && serverAlive(second) && VersionRuntimeInspector::clientState(first).running(),
              QStringLiteral("starting beta stops alpha server first and preserves its client"));
        waitAction(controller, QStringLiteral("startClient"));
        check(!VersionRuntimeInspector::clientState(first).running() && VersionRuntimeInspector::clientState(second).client
              && VersionRuntimeInspector::clientState(second).remote && serverAlive(second),
              QStringLiteral("starting beta client closes alpha client and remote before launching beta"));
        select(first.id);
        waitAction(controller, QStringLiteral("startGameCenter"));
        waitAction(controller, QStringLiteral("startClient"));
        check(!serverAlive(second) && serverAlive(first) && !VersionRuntimeInspector::clientState(second).running()
              && VersionRuntimeInspector::clientState(first).client && unrelated.state() == QProcess::Running,
              QStringLiteral("reverse switch works and never closes an unrelated process"));
        waitAction(controller, QStringLiteral("stopClient"));
        waitAction(controller, QStringLiteral("stopGameCenter"));
        controller.stopClient();
        controller.stopGameCenter();
        check(!controller.busy() && controller.clientStopStatus() == 0 && controller.stopStatus() == 0,
              QStringLiteral("closing an already stopped version retains the existing inline no-target behavior"));
        // 重新打开应用仍需依据实际路径识别旧版本，而不能依赖上次启动的内存状态。
        put(QDir(first.serverDir).filePath(QStringLiteral("fixture-mode.txt")), "close-blocked");
        waitAction(controller, QStringLiteral("startGameCenter"));
        GameController reopened;
        for (int i = 1; i < reopened.versions().size(); ++i) {
            if (reopened.versions().at(i).toMap().value(QStringLiteral("id")).toString() == second.id) {
                reopened.selectVersion(i); waitVersionSelection(reopened); break;
            }
        }
        const QByteArray trace = get(QDir(second.serverDir).filePath(QStringLiteral("trace.txt")));
        waitAction(reopened, QStringLiteral("startGameCenter"), false);
        check(!reopened.busy() && reopened.startStatus() == 3 && !serverAlive(second)
              && get(QDir(second.serverDir).filePath(QStringLiteral("trace.txt"))) == trace
              && reopened.startStatusMessage().contains(QStringLiteral("关闭失败")) && serverAlive(first),
              QStringLiteral("a newly opened controller detects the old version and aborts when its shutdown fails"), reopened.startStatusMessage());
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--usage-guide-readback")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, args.value(2));
        UsageGuideController guide;
        const bool expected = args.value(3) == QStringLiteral("true");
        guide.beginOnLaunch();
        check(guide.enabled() == expected && guide.active() == expected,
              QStringLiteral("guide preference and launch behavior survive a separate process restart"));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--usage-guide")) {
        QTemporaryDir preferences;
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, preferences.path());
        const auto verifyRestart = [&](bool enabled) {
            QProcess child;
            child.start(app.applicationFilePath(), {QStringLiteral("--usage-guide-readback"), preferences.path(),
                        enabled ? QStringLiteral("true") : QStringLiteral("false")});
            check(child.waitForFinished(15000) && child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                  QStringLiteral("saved guide setting takes effect after restart"), QString::fromUtf8(child.readAllStandardError()));
        };
        GameController controller;
        auto *guide = qobject_cast<UsageGuideController *>(controller.usageGuide());
        auto *manual = qobject_cast<UsageGuideSession *>(controller.usageDemo());
        check(guide && manual && guide->enabled() && !guide->active(), QStringLiteral("first-run guide defaults to enabled with an independent manual session"));
        controller.setNavigationPageVisible(QStringLiteral("game"), false);
        const QStringList navigation = controller.visibleNavigationPages();
        QSignalSpy busyChanges(&controller, &GameController::busyChanged);
        QSignalSpy selectionChanges(&controller, &GameController::selectionChanged);
        QSignalSpy operations(&controller, &GameController::operationFinished);
        const QString selected = controller.selectedVersion();
        QQmlApplicationEngine engine;
        QStringList warnings;
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine, [&](const QList<QQmlError> &errors) {
            for (const auto &item : errors) warnings.append(item.toString());
        });
        engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
        engine.load(QUrl(QStringLiteral("qrc:/main.qml")));
        if (!check(!engine.rootObjects().isEmpty(), QStringLiteral("load contextual guide UI"), warnings.join('\n'))) return 1;
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        window->resize(1408, 792);
        QTest::qWait(400);
        auto *overlay = window->findChild<QObject *>(QStringLiteral("usageGuideOverlay"));
        auto *popup = window->findChild<QObject *>(QStringLiteral("usageGuidePopup"));
        auto *board = findItem(window->contentItem(), QStringLiteral("usageGuideBoard"));
        auto *next = findItem(board, QStringLiteral("guideBoardNext"));
        auto *previous = findItem(board, QStringLiteral("guideBoardPrevious"));
        auto *replay = findItem(board, QStringLiteral("guideBoardReplay"));
        auto *demo = findItem(board, QStringLiteral("usageGuideDemo"));
        if (!check(overlay && popup && board && next && previous && replay && demo && guide->active()
                   && overlay->property("visible").toBool() && !popup->property("visible").toBool(),
                   QStringLiteral("first launch opens the contextual overlay instead of the demonstration popup"))) return 1;
        check(window->property("currentPage").toInt() == 0 && controller.visibleNavigationPages() == navigation,
              QStringLiteral("guide reveals game controls without changing hidden navigation preferences"));
        auto *overlayContent = overlay->property("contentItem").value<QQuickItem *>();
        auto *frame = findItem(overlayContent, QStringLiteral("guideFocusFrame"));
        auto *arrow = findItem(overlayContent, QStringLiteral("guideAttentionArrow"));
        const qreal initialPulse = frame ? frame->property("pulse").toReal() : 0;
        const qreal initialMovement = arrow ? arrow->property("movement").toReal() : 0;
        QTest::qWait(100);
        check(frame && arrow && frame->property("pulse").toReal() != initialPulse && arrow->property("movement").toReal() != initialMovement,
              QStringLiteral("focus frame expands and the arrow animates toward the board"));
        const QStringList targetNames{QStringLiteral("versionBox"), QStringLiteral("startServer"), QStringLiteral("stopServer"),
                                      QStringLiteral("startClient"), QStringLiteral("stopClient")};
        QImage masked;
        for (int index = 0; index < targetNames.size(); ++index) {
            auto *target = findItem(window->contentItem(), targetNames.at(index));
            for (const QSize size : {QSize(1408, 792), QSize(650, 400), QSize(900, 580)}) {
                window->resize(size);
                QTest::qWait(300);
                const QRectF hole = overlay->property("focusRect").toRectF();
                const QPointF topLeft = target->mapToScene(QPointF());
                const QRectF panel(board->mapToScene(QPointF()), QSizeF(board->width(), board->height()));
                check(hole.contains(QRectF(topLeft, QSizeF(target->width(), target->height())))
                      && hole.top() >= 0 && hole.bottom() <= window->height() && !hole.intersects(panel)
                      && panel.left() >= 0 && panel.right() <= window->width() && panel.bottom() <= window->height(),
                      QStringLiteral("step %1 tracks its real control and keeps the board beside it at %2x%3")
                          .arg(index + 1).arg(size.width()).arg(size.height()),
                      QStringLiteral("hole=%1,%2 %3x%4 panel=%5,%6 %7x%8")
                          .arg(hole.x()).arg(hole.y()).arg(hole.width()).arg(hole.height())
                          .arg(panel.x()).arg(panel.y()).arg(panel.width()).arg(panel.height()));
            }
            window->resize(1408, 792);
            QTest::qWait(300);
            if (index == 0) masked = window->grabWindow();
            QSignalSpy clicks(target, index == 0 ? SIGNAL(activated(int)) : SIGNAL(clicked()));
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                target->mapToScene(QPointF(target->width() / 2, target->height() / 2)).toPoint());
            QTest::qWait(80);
            check(clicks.isEmpty(), QStringLiteral("input shield blocks real clicks on %1").arg(targetNames.at(index)));
            QMetaObject::invokeMethod(replay, "clicked");
            if (index == 0) {
                QTest::qWait(1400);
                check(demo->property("listExpanded").toBool(), QStringLiteral("board demonstrates expanding the version dropdown"));
                QTest::qWait(2000);
            } else QTest::qWait(3400);
            check(demo->property("finished").toBool(), QStringLiteral("board step %1 completes its simulated operation").arg(index + 1));
            if (index == 1) {
                QMetaObject::invokeMethod(previous, "clicked");
                check(guide->stepIndex() == 0, QStringLiteral("previous step updates the guide session"));
                QMetaObject::invokeMethod(next, "clicked");
            }
            QMetaObject::invokeMethod(next, "clicked");
        }
        QTest::qWait(250);
        check(!guide->active() && !guide->enabled() && !overlay->property("visible").toBool()
              && window->property("currentPage").toInt() == 1 && controller.visibleNavigationPages() == navigation,
              QStringLiteral("completion persists disabled state and restores the original page and navigation"));
        verifyRestart(false);
        window->setProperty("currentPage", 0);
        QTest::qWait(300);
        const QImage clear = window->grabWindow();
        auto difference = [](const QImage &first, const QImage &second, const QRect &region) {
            if (first.isNull() || second.isNull() || first.size() != second.size()) return -1.0;
            double sum = 0;
            int count = 0;
            const QRect area = region.intersected(first.rect());
            for (int y = area.top(); y <= area.bottom(); ++y) {
                for (int x = area.left(); x <= area.right(); ++x) {
                    const QColor a = first.pixelColor(x, y), b = second.pixelColor(x, y);
                    sum += qAbs(a.red() - b.red()) + qAbs(a.green() - b.green()) + qAbs(a.blue() - b.blue());
                    count += 3;
                }
            }
            return count ? sum / count : -1.0;
        };
        const qreal scale = clear.devicePixelRatio();
        auto *version = findItem(window->contentItem(), QStringLiteral("versionBox"));
        const QPointF position = version->mapToScene(QPointF(4, 4));
        const QRect selectedArea(int(position.x() * scale), int(position.y() * scale),
                                 int((version->width() - 8) * scale), int((version->height() - 8) * scale));
        auto *realServer = findItem(window->contentItem(), QStringLiteral("startServer"));
        const QPointF serverPosition = realServer->mapToScene(QPointF(10, 4));
        const QRect maskedArea(int(serverPosition.x() * scale), int(serverPosition.y() * scale), 80 * scale, 22 * scale);
        check(difference(masked, clear, selectedArea) >= 0 && difference(masked, clear, selectedArea) < 5
              && difference(masked, clear, maskedArea) > 8,
              QStringLiteral("rendered glass mask preserves the selected control and obscures other content"),
              QStringLiteral("clear difference=%1, masked difference=%2").arg(difference(masked, clear, selectedArea)).arg(difference(masked, clear, maskedArea)));
        QTest::mouseMove(window, QPoint(window->width() - 4, window->height() - 4));
        guide->setEnabled(true);
        auto *stepsButton = findItem(window->contentItem(), QStringLiteral("operationStepsButton"));
        auto *benefits = findItem(window->contentItem(), QStringLiteral("benefitsButton"));
        check(stepsButton && benefits && stepsButton->mapToScene(QPointF(stepsButton->width(), 0)).x()
              < benefits->mapToScene(QPointF()).x(), QStringLiteral("operation steps button sits beside benefits"));
        QMetaObject::invokeMethod(stepsButton, "clicked");
        QTest::qWait(200);
        check(manual->active() && popup->property("visible").toBool() && !guide->active() && guide->enabled(),
              QStringLiteral("manual demonstration opens independently without changing the startup switch"));
        auto *popupContent = popup->property("contentItem").value<QQuickItem *>();
        auto *manualNext = findItem(popupContent, QStringLiteral("usageGuideNext"));
        auto *manualDemo = findItem(popupContent, QStringLiteral("usageGuideDemo"));
        for (int step = 0; step < 5; ++step) {
            QTest::qWait(150);
            if (step > 0) {
                auto *action = findItem(manualDemo, QStringLiteral("guideDemoAction"));
                auto *real = findItem(window->contentItem(), targetNames.at(step));
                const QColor actionColor = action->property("background").value<QObject *>()->property("color").value<QColor>();
                const QColor realColor = real->property("background").value<QObject *>()->property("color").value<QColor>();
                check(action->width() == real->width() && action->height() == real->height() && actionColor == realColor,
                      QStringLiteral("manual %1 matches the real button size and color").arg(targetNames.at(step)),
                      QStringLiteral("demo=%1x%2 %3 real=%4x%5 %6").arg(action->width()).arg(action->height()).arg(actionColor.name())
                          .arg(real->width()).arg(real->height()).arg(realColor.name()));
                QMetaObject::invokeMethod(action, "clicked");
            }
            QMetaObject::invokeMethod(manualNext, "clicked");
        }
        QTest::qWait(200);
        check(!manual->active() && !popup->property("visible").toBool() && guide->enabled(),
              QStringLiteral("finishing the manual demonstration does not disable the next startup guide"));
        verifyRestart(true);
        guide->beginOnLaunch();
        check(!guide->active(), QStringLiteral("re-enabling schedules the next launch without restarting this session"));
        check(controller.selectedVersion() == selected && !controller.busy() && busyChanges.isEmpty()
              && selectionChanges.isEmpty() && operations.isEmpty() && controller.startStatus() == 0
              && controller.stopStatus() == 0 && controller.versionClientStatus() == 0 && controller.clientStopStatus() == 0,
              QStringLiteral("contextual guide and manual demonstrations never invoke real business operations"));
        check(warnings.isEmpty(), QStringLiteral("guide and demonstrations have no QML binding or layout warnings"), warnings.join('\n'));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--benefits-ui")) {
        QTemporaryDir preferences;
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, preferences.path());
        GameController controller;
        controller.usageGuide()->setProperty("enabled", false);
        QQmlApplicationEngine engine;
        QStringList warnings;
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine, [&](const QList<QQmlError> &errors) {
            for (const auto &item : errors) warnings.append(item.toString());
        });
        engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
        engine.load(QUrl(QStringLiteral("qrc:/main.qml")));
        if (!check(!engine.rootObjects().isEmpty(), QStringLiteral("load benefits UI"))) return 1;
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        auto *button = findItem(window->contentItem(), QStringLiteral("benefitsButton"));
        auto *settings = findItem(window->contentItem(), QStringLiteral("settingsButton"));
        auto *popup = window->findChild<QObject *>(QStringLiteral("benefitsPopup"));
        if (!check(button && settings && popup, QStringLiteral("find red-envelope benefits button and popup"))) return 1;
        QTest::qWait(100);
        check(button->mapToScene(QPointF(button->width(), 0)).x() < settings->mapToScene(QPointF()).x(),
              QStringLiteral("benefits button sits beside settings with a gap"));
        QMetaObject::invokeMethod(button, "clicked");
        QTest::qWait(200);
        auto *message = popup->findChild<QQuickItem *>(QStringLiteral("benefitsMessage"));
        auto *picture = popup->findChild<QQuickItem *>(QStringLiteral("benefitsGroupImage"));
        const QString expected = QStringLiteral("使用过程中有任何问题都可以添加下的QQ群找群主解决！\n群内架设有免费的合击版本可以体验！！！\n球球群：\n1060021803");
        check(popup->property("visible").toBool() && message && message->property("text").toString() == expected,
              QStringLiteral("benefits popup displays the exact supplied message"));
        check(picture && picture->property("status").toInt() == 1 && !QImage(QStringLiteral(":/images/benefits-group.png")).isNull(),
              QStringLiteral("supplied group image loads from embedded resources"));
        if (picture && message) {
            check(qAbs(picture->x() + picture->width() / 2 - picture->parentItem()->width() / 2) < 1 &&
                      picture->y() >= message->y() + message->height(),
                  QStringLiteral("image is horizontally centered below the message"));
        }
        QMetaObject::invokeMethod(popup, "close");
        QTest::qWait(200);
        check(!popup->property("visible").toBool() && !controller.busy(), QStringLiteral("closing benefits leaves other operations available"));
        window->resize(650, 400);
        QMetaObject::invokeMethod(button, "clicked");
        QTest::qWait(100);
        check(popup->property("width").toReal() <= window->width() && popup->property("height").toReal() <= window->height(),
              QStringLiteral("benefits popup fits the minimum window size"));
        check(warnings.isEmpty(), QStringLiteral("benefits UI has no QML binding or layout warnings"), warnings.join(QLatin1Char('\n')));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--version-path-profiles")) {
        versionPathProfiles();
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--verify-path-copy")) {
        QTemporaryDir temporary;
        const QDir source(args.value(2));
        VersionInfo version;
        version.id = QStringLiteral("real-copy");
        version.name = QStringLiteral("真实配置副本");
        version.serverDir = QDir(temporary.path()).filePath(QStringLiteral("MirServer"));
        version.legacyServerRoots << QStringLiteral("D:\\MirServer");
        QMap<QString, QByteArray> originals;
        int missing = 0;
        for (const QString &relative : PathReplacement::targetFiles()) {
            const QString path = source.filePath(relative);
            if (!QFileInfo::exists(path)) {
                ++missing;
                continue;
            }
            originals.insert(relative, get(path));
            put(QDir(version.serverDir).filePath(relative), originals.value(relative));
        }
        if (!check(!originals.isEmpty(), QStringLiteral("read real configuration files into an isolated copy"))) return 1;
        const auto result = PathReplacement::run(temporary.path(), version);
        int succeeded = 0, failed = 0;
        for (const QVariant &file : result.files) {
            if (file.toMap().value("status").toInt() == 2) ++succeeded;
            else ++failed;
        }
        check(succeeded == originals.size() && failed == missing,
              QStringLiteral("real configuration copy independently replaces %1 files and reports %2 missing files").arg(succeeded).arg(missing),
              result.report);
        bool preserved = true;
        for (auto it = originals.begin(); it != originals.end(); ++it)
            preserved = preserved && get(source.filePath(it.key())) == it.value();
        check(preserved, QStringLiteral("real source configuration files remain byte-for-byte unchanged"));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--independent-paths")) {
        independentPaths();
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--custom-setup-paths")) {
        customSetupPaths();
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--navigation-settings-child")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, args.value(2));
        GameController controller;
        const QStringList expected = args.value(3).split(QLatin1Char(','), Qt::SkipEmptyParts);
        check(controller.visibleNavigationPages() == expected, QStringLiteral("restore navigation choices after restart"));
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
        engine.load(QUrl(QStringLiteral("qrc:/main.qml")));
        if (!check(!engine.rootObjects().isEmpty(), QStringLiteral("restore navigation UI after restart"))) return 1;
        QTest::qWait(100);
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        auto *bar = findItem(window->contentItem(), QStringLiteral("navigationBar"));
        check(bar && bar->property("count").toInt() == expected.size(), QStringLiteral("restored navigation shows only saved pages"));
        const int firstPage = expected.isEmpty() ? -1 : expected.first() == QStringLiteral("game") ? 0
            : expected.first() == QStringLiteral("environment") ? 1 : expected.first() == QStringLiteral("patch") ? 2
            : expected.first() == QStringLiteral("paths") ? 3 : 4;
        check(window->property("currentPage").toInt() == firstPage, QStringLiteral("restored UI selects the first visible page"));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--refresh-version-registry")) {
        if (args.value(2).isEmpty()) return 2;
        VersionRegistry registry(args.value(2));
        QString error;
        check(registry.reload(&error, false), QStringLiteral("refresh actual version registry without changing server files"), error);
        for (const QVariant &choice : registry.choices()) qInfo().noquote() << choice.toMap().value("name").toString();
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--offline-discovery")) {
        offlineDiscovery();
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--serverid-fixture")) {
        for (const QString &testCase : {QStringLiteral("state-four"), QStringLiteral("state-zero"),
                 QStringLiteral("state-stderr"), QStringLiteral("gbk"), QStringLiteral("not-running"),
                 QStringLiteral("stdin-eof"), QStringLiteral("install-error"), QStringLiteral("start-error"), QStringLiteral("missing")}) {
            if (!args.value(3).isEmpty() && args.value(3) != testCase) continue;
            QTemporaryDir temp(QDir::temp().filePath(QStringLiteral("AutoPy 环境安装 [验收]-XXXXXX")));
            const QDir root(temp.path());
            const QString runner = root.filePath(QStringLiteral("AutoPyIntegration.exe"));
            put(runner, get(app.applicationFilePath()));
            if (testCase != QStringLiteral("missing"))
                put(root.filePath(QStringLiteral("ServerID/OLRegServer.exe")), get(args.value(2)));
            put(root.filePath(QStringLiteral("ServerID/mode.txt")), testCase.toUtf8());
            QProcess child;
            child.start(runner, {QStringLiteral("--serverid-child"), testCase});
            const bool finished = child.waitForFinished(120000);
            const QString output = QString::fromLocal8Bit(child.readAllStandardError());
            qInfo().noquote() << output;
            check(finished && child.exitCode() == 0, QStringLiteral("ServerID: ") + testCase, output);
        }
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--serverid-child") || mode == QStringLiteral("--serverid-real")) {
        const bool real = mode == QStringLiteral("--serverid-real");
        QTemporaryDir settings;
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        GameController controller;
        QQmlApplicationEngine engine;
        QStringList warnings;
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) warnings << error.toString();
        });
        engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
        engine.load(QUrl(QStringLiteral("qrc:/main.qml")));
        if (!check(!engine.rootObjects().isEmpty(), QStringLiteral("load environment page"))) return 1;
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        window->setProperty("currentPage", 1);
        auto *button = findItem(window->contentItem(), QStringLiteral("registerServerId"));
        auto *transcript = window->findChild<QObject *>(QStringLiteral("serverIdTranscript"));
        if (!check(button && transcript, QStringLiteral("find environment action and transcript"))) return 1;
        QMetaObject::invokeMethod(button, "clicked");
        if (args.value(2) != QStringLiteral("missing"))
            check(controller.serverIdBusy() && controller.busy() && !button->isEnabled(),
                  QStringLiteral("environment action is asynchronous and blocks concurrent operations"));
        controller.registerServerId();
        QElapsedTimer clock;
        clock.start();
        while (controller.serverIdBusy() && clock.elapsed() < 110000) QTest::qWait(25);
        const QString text = controller.serverIdTranscript();
        qInfo().noquote() << text;
        check(!controller.serverIdBusy() && !controller.busy() && button->isEnabled(),
              QStringLiteral("all outcomes release the environment action"));
        // QML 文本编辑器将 CRLF 规范化为 LF，核对显示内容时只消除换行形式差异。
        QString displayedText = text;
        displayedText.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        check(transcript->property("text").toString() == displayedText && text.contains(QStringLiteral("标准输出:")) &&
                  text.contains(QStringLiteral("错误输出:")), QStringLiteral("raw command strings reach the QML transcript"),
              QStringLiteral("Expected %1 characters, displayed %2:\n%3").arg(text.size())
                  .arg(transcript->property("text").toString().size()).arg(transcript->property("text").toString()));
        const QString testCase = args.value(2);
        const bool expected = real || testCase.startsWith(QStringLiteral("state-")) ||
            testCase == QStringLiteral("gbk") || testCase == QStringLiteral("stdin-eof");
        if (expected) {
            check(controller.serverIdInstallStatus() == 2 && controller.serverIdStartStatus() == 2 &&
                      controller.serverIdStateStatus() == 2 && text.count(QStringLiteral("管理员权限: 是")) == 3 &&
                      text.contains(QStringLiteral("State=Running")), QStringLiteral("the elevated three-step flow accepts Running"));
            if (testCase == QStringLiteral("stdin-eof"))
                check(text.count(QStringLiteral("标准输入已关闭：True")) == 3,
                      QStringLiteral("console prompts cannot hang waiting for keyboard input"));
            if (!real)
                check(text.contains(QStringLiteral("管理员执行返回：/install")) &&
                          text.contains(QStringLiteral("管理员执行返回：/start")) &&
                          text.contains(QStringLiteral("附加状态信息。")),
                      QStringLiteral("UTF-8 and legacy Chinese output is preserved, including surrounding state text"));
            if (testCase != QStringLiteral("state-zero"))
                check(text.contains(QStringLiteral("退出码: 4")), QStringLiteral("native Running exit code 4 remains visible and succeeds"));
        } else if (testCase == QStringLiteral("not-running")) {
            check(controller.serverIdInstallStatus() == 2 && controller.serverIdStartStatus() == 2 &&
                      controller.serverIdStateStatus() == 3 && text.contains(QStringLiteral("State=NotInstalled")),
                  QStringLiteral("exit zero without Running fails with the real result"));
        } else {
            const bool startError = testCase == QStringLiteral("start-error");
            check((startError ? controller.serverIdStartStatus() : controller.serverIdInstallStatus()) == 3 &&
                      controller.serverIdStateStatus() == 0, QStringLiteral("command failure stops later steps"));
        }
        if (!real) {
            const QString tracePath = QDir(app.applicationDirPath()).filePath(QStringLiteral("ServerID/trace.log"));
            const QByteArray trace = QFileInfo::exists(tracePath) ? get(tracePath) : QByteArray();
            const int steps = testCase == QStringLiteral("missing") ? 0 : testCase == QStringLiteral("install-error") ? 1
                : testCase == QStringLiteral("start-error") ? 2 : 3;
            const QByteArray expectedTrace = (steps ? QByteArray("/install admin=True\n") : QByteArray()) +
                (steps > 1 ? QByteArray("/start admin=True\n") : QByteArray()) +
                (steps > 2 ? QByteArray("/state admin=True\n") : QByteArray());
            check(trace == expectedTrace,
                  QStringLiteral("exact commands execute once in order under an administrator token"), QString::fromUtf8(trace));
        }
        check(warnings.isEmpty(), QStringLiteral("environment execution has no QML warnings"), warnings.join(QLatin1Char('\n')));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--version-selection")) {
        for (const QString &testCase : {QStringLiteral("paths"), QStringLiteral("partial"), QStringLiteral("partial-extraction"),
                                       QStringLiteral("profile-three"), QStringLiteral("profile-extraction"), QStringLiteral("client-failure"),
                                       QStringLiteral("version-failure"), QStringLiteral("setup-custom"),
                                       QStringLiteral("setup-custom-extraction")}) {
            if (!args.value(2).isEmpty() && !args.value(2).split(QLatin1Char(',')).contains(testCase)) continue;
            QTemporaryDir temp;
            Fixture fixture(temp.path());
            fixture.setup();
            for (const QString &relative : PathReplacement::targetFiles())
                put(QDir(fixture.server).filePath(relative), "Path=D:\\MirServer\\Data\\\r\n");
            if (testCase.startsWith(QStringLiteral("setup-custom")))
                put(QDir(fixture.server).filePath(QStringLiteral("Setup.ini")), QTextCodec::codecForName("GB18030")
                    ->fromUnicode(backupSetup(QStringLiteral("F:\\2-7-180复古金币版"))));
            if (testCase == QStringLiteral("profile-three") || testCase == QStringLiteral("profile-extraction")) {
                put(QDir(QFileInfo(fixture.patch).absolutePath()).filePath(VersionRegistry::pathConfigurationFileName()),
                    QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"files", QJsonArray{"Config.ini", "DBServer/dbsrc.ini", "Mir200/!Setup.txt"}}}).toJson());
            }
            if (testCase == QStringLiteral("partial") ||
                (testCase.endsWith(QStringLiteral("-extraction")) && testCase != QStringLiteral("setup-custom-extraction")) ||
                testCase == QStringLiteral("profile-three"))
                QFile::remove(QDir(fixture.server).filePath(QStringLiteral("Setup.ini")));
            if (testCase.endsWith(QStringLiteral("-extraction"))) {
                const QString archive = fixture.root.filePath(QStringLiteral("partial.rar"));
                const QDir package(QDir(fixture.registry.collectionDir()).filePath(QStringLiteral("第三套 [BLUE]")));
                QProcess rar;
                rar.setWorkingDirectory(package.absolutePath());
                rar.start(QStringLiteral("C:/Program Files/WinRAR/Rar.exe"), {"a", "-r", archive, "*"});
                if (!check(rar.waitForFinished(30000) && rar.exitCode() == 0,
                           QStringLiteral("create real version RAR containing three configuration files"))) return 1;
                for (const QString &relative : PathReplacement::targetFiles())
                    QFile::remove(QDir(fixture.server).filePath(relative));
                QFile::remove(QDir(fixture.server).filePath(QStringLiteral("GameCenter.exe")));
                check(QFile::rename(archive, package.filePath(QStringLiteral("完整.rar"))),
                      QStringLiteral("prepare real archive-only version selection"));
            }
            if (testCase == QStringLiteral("client-failure"))
                put(QDir(fixture.client).filePath("broken.rar"), "invalid archive");
            if (testCase == QStringLiteral("version-failure")) {
                QFile::remove(QDir(fixture.server).filePath("GameCenter.exe"));
                put(QDir(fixture.server).filePath("../../broken.rar"), "invalid archive");
            }
            const QString runner = fixture.root.filePath("AutoPyIntegration.exe");
            put(runner, get(app.applicationFilePath()));
            QProcess child;
            child.start(runner, {QStringLiteral("--version-selection-child"), testCase});
            const bool finished = child.waitForFinished(60000);
            const QString output = QString::fromUtf8(child.readAllStandardError());
            qInfo().noquote() << output;
            check(finished && child.exitCode() == 0,
                  QStringLiteral("automatic selection: ") + testCase, output);
        }
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--version-selection-child")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                          QDir(app.applicationDirPath()).filePath("test-settings"));
        GameController controller;
        QQmlApplicationEngine engine;
        QStringList warnings;
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) warnings << error.toString();
        });
        engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
        engine.load(QUrl(QStringLiteral("qrc:/main.qml")));
        if (!check(!engine.rootObjects().isEmpty(), QStringLiteral("load selection UI"))) return 1;
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        auto *indicator = findItem(window->contentItem(), QStringLiteral("versionSelectionIndicator"));
        auto *report = findItem(window->contentItem(), QStringLiteral("pathReport"));
        auto *automatic = findItem(window->contentItem(), QStringLiteral("automaticPathStatus"));
        auto *box = findItem(window->contentItem(), QStringLiteral("versionBox"));
        auto *start = findItem(window->contentItem(), QStringLiteral("startServer"));
        if (!check(indicator && report && automatic && box && start, QStringLiteral("selection and path UI share controller state"))) return 1;
        int index = 0;
        for (int i = 1; i < controller.versions().size(); ++i)
            if (controller.versions().at(i).toMap().value("id").toString() == "third") index = i;
        QSignalSpy completed(&controller, &GameController::operationFinished);
        QSignalSpy busy(&controller, &GameController::busyChanged);
        controller.selectVersion(index);
        check(controller.busy() && controller.versionSelectionStatus() == 1 &&
                  !box->isEnabled() && !start->isEnabled() && indicator->property("status").toInt() == 1,
              QStringLiteral("selection exposes progress and disables concurrent actions"));
        controller.selectVersion(0);
        controller.startGameCenter();
        check(controller.startStatus() == 0, QStringLiteral("selection does not start a server"));
        if (completed.isEmpty()) completed.wait(30000);
        check(completed.size() == 1 && !controller.busy() && window->property("currentPage").toInt() == 0,
              QStringLiteral("one final selection result keeps the launch page"));
        auto *feedbackDialog = window->findChild<QObject *>(QStringLiteral("resultDialog"));
        check(feedbackDialog && !feedbackDialog->property("visible").toBool(),
              QStringLiteral("version selection failures remain inline without a modal dialog"));
        auto *notice = findItem(window->contentItem(), QStringLiteral("pathConfigurationNotice"));
        check(notice && notice->isVisible() == !controller.pathConfigurationMessage().isEmpty(),
              QStringLiteral("path profile notice is shown below the version selector only when needed"));
        Fixture fixture(app.applicationDirPath());
        if (args.value(2) == QStringLiteral("profile-three") || args.value(2) == QStringLiteral("profile-extraction")) {
            check(controller.versionSelectionStatus() == 2 && controller.pathStatus() == 1 && controller.pathResults().size() == 3 &&
                      controller.pathReplacementFiles().size() == 3 && !notice->isVisible() &&
                      !controller.pathReplacementFiles().contains(QStringLiteral("Setup.ini")) &&
                      !QFileInfo::exists(QDir(fixture.server).filePath(QStringLiteral("Setup.ini"))),
                  QStringLiteral("selection uses only the three bundled profile entries and reports success"), controller.pathReport());
            auto *scope = findItem(window->contentItem(), QStringLiteral("pathReplacementScope"));
            check(scope && scope->property("text").toString().contains(QStringLiteral("3 个文件")) &&
                      !scope->property("text").toString().contains(QStringLiteral("Setup.ini")),
                  QStringLiteral("path page lists the three configured files instead of a fixed four-file list"));
            if (args.value(2) == QStringLiteral("profile-extraction"))
                check(controller.extractionStatus() == 2, QStringLiteral("RAR extraction preserves and recognizes its bundled path profile"));
            summaryLaunchFeedback(controller, window);
            const QString profile = QDir(QFileInfo(fixture.patch).absolutePath()).filePath(VersionRegistry::pathConfigurationFileName());
            QFile::remove(profile);
            completed.clear();
            controller.selectVersion(index);
            if (completed.isEmpty()) completed.wait(30000);
            check(controller.pathReplacementFiles().size() == 4 && controller.pathConfigurationMessage().contains(QStringLiteral("未识别到路径配置文件")) &&
                      notice->isVisible() && QFileInfo::exists(profile) && controller.pathResults().size() == 4,
                  QStringLiteral("deleting a profile while the UI is open immediately restores four defaults and displays the missing-profile notice"));
        } else if (args.value(2) == QStringLiteral("partial") || args.value(2) == QStringLiteral("partial-extraction")) {
            if (args.value(2) == QStringLiteral("partial-extraction"))
                check(controller.extractionStatus() == 2 && controller.pathConfigurationMessage().contains(QStringLiteral("未识别到路径配置文件")),
                      QStringLiteral("real extraction finishes before replacement and missing bundled profile displays its default-list notice"));
            check(controller.versionSelectionStatus() == 3 && controller.pathResults().size() == 4 &&
                      controller.pathResults().first().toMap().value("status").toInt() == 3 &&
                      controller.versionSelectionMessage().contains(QStringLiteral("部分成功")),
                  QStringLiteral("automatic selection reports partial success without rejecting valid files"), controller.pathReport());
            bool correct = !QFileInfo::exists(QDir(fixture.server).filePath(QStringLiteral("Setup.ini")));
            const QByteArray native = QTextCodec::codecForName("GB18030")->fromUnicode(QDir::toNativeSeparators(fixture.server));
            for (int i = 0; i < 4; ++i) {
                auto *launchResult = findItem(window->contentItem(), QStringLiteral("launchPathFileResult%1").arg(i));
                auto *pathResult = findItem(window->contentItem(), QStringLiteral("pathFileResult%1").arg(i));
                correct = correct && !launchResult && pathResult &&
                    pathResult->property("status").toInt() == (i ? 2 : 3);
                if (i) correct = correct && get(QDir(fixture.server).filePath(PathReplacement::targetFiles().at(i))).contains(native);
            }
            check(correct, QStringLiteral("per-file results remain on the path page and are removed from the launch page"));
            summaryLaunchFeedback(controller, window);
            auto *document = qvariant_cast<QQuickTextDocument *>(report->property("textDocument"));
            if (check(document, QStringLiteral("path report exposes its rendered rich-text document"))) {
                const QTextCursor failed = document->textDocument()->find(QStringLiteral("Setup.ini"));
                const QTextCursor succeeded = document->textDocument()->find(QStringLiteral("Config.ini"));
                check(!failed.isNull() && !succeeded.isNull() && failed.charFormat().foreground().color() == QColor("#BA455A") &&
                          succeeded.charFormat().foreground().color() == QColor("#198568"),
                      QStringLiteral("rendered failed content is red and successful content is green"));
            }
            auto *dialog = window->findChild<QObject *>(QStringLiteral("resultDialog"));
            if (dialog) QMetaObject::invokeMethod(dialog, "close");
            window->setProperty("currentPage", 3);
            QTest::qWait(100);
            auto *replace = findItem(window->contentItem(), QStringLiteral("replacePaths"));
            if (!check(replace && replace->isVisible(), QStringLiteral("manual path replacement remains available after partial automatic success"))) return 1;
#ifdef Q_OS_WIN
            const QString config = QDir(fixture.server).filePath(QStringLiteral("Config.ini"));
            put(config, "Path=D:\\MirServer\\Data\\\r\n");
            const QString nativeConfig = QDir::toNativeSeparators(config);
            const HANDLE held = CreateFileW(reinterpret_cast<LPCWSTR>(nativeConfig.utf16()), GENERIC_READ, FILE_SHARE_READ,
                                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (check(held != INVALID_HANDLE_VALUE, QStringLiteral("hold real UI target against writes"))) {
                completed.clear();
                QMetaObject::invokeMethod(replace, "clicked");
                if (completed.isEmpty()) completed.wait(30000);
                bool mixed = completed.size() == 1 && !completed.first().first().toBool() && controller.pathResultStatus() == 3;
                for (int i = 0; i < 4; ++i)
                    mixed = mixed && controller.pathResults().at(i).toMap().value("status").toInt() == (i < 2 ? 3 : 2);
                check(mixed, QStringLiteral("manual UI reports two failures and two independent successes"), controller.pathReport());
                check(!dialog->property("visible").toBool(), QStringLiteral("manual path replacement failure does not open a modal dialog"));
                auto *rendered = qvariant_cast<QQuickTextDocument *>(report->property("textDocument"));
                const QTextCursor failedChange = rendered->textDocument()->find(QStringLiteral("替换前"));
                check(!failedChange.isNull() && failedChange.charFormat().foreground().color() == QColor("#BA455A"),
                      QStringLiteral("failed replacement content is rendered in red in the manual report"));
                CloseHandle(held);
                if (dialog) QMetaObject::invokeMethod(dialog, "close");
            }
#endif
            put(QDir(fixture.server).filePath(QStringLiteral("Setup.ini")), "Path=D:\\MirServer\\Data\\\r\n");
            completed.clear();
            QMetaObject::invokeMethod(replace, "clicked");
            if (completed.isEmpty()) completed.wait(30000);
            check(completed.size() == 1 && completed.first().first().toBool() && controller.pathResultStatus() == 2 &&
                      controller.pathStatus() == 1 && automatic->property("status").toInt() == 2 && reportIsSynchronized(report, controller),
                  QStringLiteral("manual retry repairs failed files and updates the summary to green"), controller.pathReport());
        } else if (args.value(2) != QStringLiteral("paths") && !args.value(2).startsWith(QStringLiteral("setup-custom"))) {
            check(controller.extractionStatus() == 3 && controller.versionSelectionStatus() == 3 &&
                      !completed.first().first().toBool() && !QDir(fixture.root.filePath("PathBackups")).exists(),
                  QStringLiteral("failed extraction stops before path configuration"), controller.versionSelectionMessage());
            for (const QString &relative : PathReplacement::targetFiles())
                check(get(QDir(fixture.server).filePath(relative)) == "Path=D:\\MirServer\\Data\\\r\n",
                      QStringLiteral("extraction failure preserves ") + relative);
        } else {
            if (args.value(2).startsWith(QStringLiteral("setup-custom"))) {
                const QString setup = QDir(fixture.server).filePath(QStringLiteral("Setup.ini"));
                const QByteArray expected = QTextCodec::codecForName("GB18030")->fromUnicode(
                    backupSetup(QDir::toNativeSeparators(fixture.server)));
                check(get(setup) == expected && controller.pathResults().first().toMap().value("replacements").toInt() == 9,
                      QStringLiteral("version selection replaces all nine backup paths without changing WinRAR"), controller.pathReport());
                if (args.value(2).endsWith(QStringLiteral("-extraction")))
                    check(controller.extractionStatus() == 2, QStringLiteral("real RAR extraction completes before custom-root replacement"));
                window->setProperty("currentPage", 3);
                QTest::qWait(100);
                put(setup, QTextCodec::codecForName("GB18030")->fromUnicode(backupSetup(QStringLiteral("F:\\2-7-180复古金币版"))));
                completed.clear();
                auto *replace = findItem(window->contentItem(), QStringLiteral("replacePaths"));
                QMetaObject::invokeMethod(replace, "clicked");
                if (completed.isEmpty()) completed.wait(30000);
                check(completed.size() == 1 && completed.first().first().toBool() && get(setup) == expected && controller.pathStatus() == 1,
                      QStringLiteral("manual path-page button also repairs the same custom Setup.ini"), controller.pathReport());
                window->setProperty("currentPage", 0);
            }
            check(controller.pathStatus() == 1 && controller.versionSelectionStatus() == 2 &&
                      completed.first().first().toBool() && indicator->property("status").toInt() == 2 &&
                      automatic->property("status").toInt() == 2 &&
                      box->property("background").value<QObject *>()->property("color").value<QColor>() == QColor("#E8F7EF") &&
                      reportIsSynchronized(report, controller) &&
                      controller.pathReport().contains(QStringLiteral("替换前")) && controller.pathReport().contains(QStringLiteral("替换后")),
                  QStringLiteral("automatic replacement verifies paths and synchronizes the hidden report"), controller.pathReport());
            summaryLaunchFeedback(controller, window);
            check(busy.size() >= 2, QStringLiteral("busy brackets the whole selection transaction"));
            const QDir backups(fixture.root.filePath("PathBackups/third"));
            const QStringList backupEntries = backups.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
            const QString config = QDir(fixture.server).filePath("Config.ini");
            const QByteArray bytes = get(config);
            const QDateTime modified = QFileInfo(config).lastModified();
            completed.clear();
            controller.selectVersion(index);
            if (completed.isEmpty()) completed.wait(30000);
            check(!controller.busy() && completed.size() == 1 && controller.versionSelectionStatus() == 2 &&
                      controller.versionSelectionMessage().contains(QStringLiteral("无需替换")) && get(config) == bytes &&
                      QFileInfo(config).lastModified() == modified && backups.entryList(QDir::Dirs | QDir::NoDotAndDotDot) == backupEntries,
                  QStringLiteral("matching paths skip replacement, writes and backups"));
            const QString missing = QDir(fixture.server).filePath("DBServer/dbsrc.ini");
            QFile::rename(missing, missing + ".saved");
            completed.clear();
            controller.selectVersion(index);
            if (completed.isEmpty()) completed.wait(30000);
            check(completed.size() == 1 && !completed.first().first().toBool() && controller.versionSelectionStatus() == 3 &&
                      controller.pathStatus() == 3 && get(config) == bytes && report->property("text").toString().contains("dbsrc.ini"),
                  QStringLiteral("inspection failure reports only the missing file while other files remain current"));
            QFile::rename(missing + ".saved", missing);
            auto *dialog = window->findChild<QObject *>(QStringLiteral("resultDialog"));
            if (dialog) QMetaObject::invokeMethod(dialog, "close");
#ifdef Q_OS_WIN
            put(config, "Path=D:\\MirServer\\Data\\\r\n");
            const QString native = QDir::toNativeSeparators(config);
            HANDLE held = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ, FILE_SHARE_READ,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            check(held != INVALID_HANDLE_VALUE, QStringLiteral("hold configuration against writes"));
            completed.clear();
            controller.selectVersion(index);
            if (completed.isEmpty()) completed.wait(30000);
            check(completed.size() == 1 && !completed.first().first().toBool() && controller.versionSelectionStatus() == 3 &&
                      !controller.busy() && controller.pathReport().contains(QStringLiteral("失败")) &&
                      reportIsSynchronized(report, controller),
                  QStringLiteral("replacement write failure releases UI and synchronizes failure details"));
            if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
            if (dialog) QMetaObject::invokeMethod(dialog, "close");
            controller.selectVersion(index);
            waitVersionSelection(controller);
            check(controller.versionSelectionStatus() == 2, QStringLiteral("same selection can retry after failure"));
#endif
            window->setProperty("currentPage", 3);
            QTest::qWait(100);
            check(report->isVisible() && reportIsSynchronized(report, controller),
                  QStringLiteral("opening the path page shows the completed automatic report"));
        }
        check(warnings.isEmpty(), QStringLiteral("no selection QML warnings"), warnings.join(QLatin1Char('\n')));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--settings-readback")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, args.value(2));
        GameController controller;
        check(controller.autoConfigureGameCenter() == (args.value(3) == QStringLiteral("true")),
              QStringLiteral("startup preference survives a new process"));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--startup-settings")) {
        QTemporaryDir preferences;
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, preferences.path());
        GameController controller;
        check(controller.autoConfigureGameCenter(), QStringLiteral("startup configuration defaults to enabled"));
        for (bool enabled : {false, true}) {
            controller.setAutoConfigureGameCenter(enabled);
            QProcess child;
            child.start(app.applicationFilePath(), {QStringLiteral("--settings-readback"), preferences.path(),
                        enabled ? QStringLiteral("true") : QStringLiteral("false")});
            check(child.waitForFinished(15000) && child.exitCode() == 0,
                  QStringLiteral("both checkbox states persist across process restart"),
                  QString::fromUtf8(child.readAllStandardError()));
        }
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--startup-sequence-fixture")) {
        const QString fixtureBinary = args.value(2);
        for (const QString &testCase : {QStringLiteral("enabled"), QStringLiteral("existing"),
                 QStringLiteral("direct"), QStringLiteral("failed"), QStringLiteral("snapshot"),
                 QStringLiteral("paths-missing"), QStringLiteral("paths-locked"), QStringLiteral("profile-three"),
                 QStringLiteral("close-blocked")}) {
            if (!args.value(3).isEmpty() && !args.value(3).split(QLatin1Char(',')).contains(testCase)) continue;
            QTemporaryDir temp(QDir::temp().filePath(QStringLiteral("AutoPy 启动顺序 [测试]-XXXXXX")));
            Fixture fixture(temp.path());
            fixture.setup();
            const QDir server(fixture.server);
            const QString controllerExe = server.filePath(QStringLiteral("GameCenter.exe"));
            const QString engineExe = server.filePath(QStringLiteral("Mir200/M2Server.exe"));
            put(controllerExe, get(fixtureBinary));
            put(engineExe, get(fixtureBinary));
            put(QDir(fixture.client).filePath(QStringLiteral("Data/base.wzl")), "fixture");
            put(QDir(fixture.client).filePath(QStringLiteral("Map/0.map")), "fixture");
            for (const QString &relative : PathReplacement::targetFiles())
                put(server.filePath(relative), QTextCodec::codecForName("GB18030")->fromUnicode(
                    QStringLiteral("[GameConf]\r\nGameDirectory=%1\\\r\nPath=%1\\Data\\\r\n")
                        .arg(QDir::toNativeSeparators(fixture.server))));
            if (testCase == QStringLiteral("paths-missing") || testCase == QStringLiteral("profile-three"))
                QFile::remove(server.filePath(QStringLiteral("Setup.ini")));
            if (testCase == QStringLiteral("paths-locked"))
                put(server.filePath(QStringLiteral("Setup.ini")), "Path=D:\\MirServer\\Data\\\r\n");
            if (testCase == QStringLiteral("profile-three"))
                put(QDir(QFileInfo(fixture.patch).absolutePath()).filePath(VersionRegistry::pathConfigurationFileName()),
                    QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"files", QJsonArray{"Config.ini", "DBServer/dbsrc.ini", "Mir200/!Setup.txt"}}}).toJson());
            put(server.filePath(QStringLiteral("fixture-mode.txt")), testCase == QStringLiteral("failed") ? "save-error"
                : testCase == QStringLiteral("close-blocked") ? "close-blocked" : "success");
            const QString runner = fixture.root.filePath(QStringLiteral("AutoPyIntegration.exe"));
            put(runner, get(app.applicationFilePath()));
            QProcess existing;
            if (testCase == QStringLiteral("existing")) {
                existing.start(controllerExe, QStringList{});
                check(existing.waitForStarted(), QStringLiteral("prepare an already open fixture controller"));
                QTest::qWait(350);
            }
            QProcess child;
            child.start(runner, {QStringLiteral("--startup-sequence-child"), testCase});
            check(child.waitForFinished(180000) && child.exitCode() == 0,
                  QStringLiteral("startup sequence case: ") + testCase, QString::fromUtf8(child.readAllStandardError()));
            const QByteArray trace = get(server.filePath(QStringLiteral("trace.txt")));
            const bool direct = testCase == QStringLiteral("direct") || testCase == QStringLiteral("paths-locked") || testCase == QStringLiteral("profile-three");
            const bool failed = testCase == QStringLiteral("failed");
            check(trace.count("ready\r\n") == 1, QStringLiteral("the configured controller is not reopened"), QString::fromUtf8(trace));
            if (failed)
                check(!trace.contains("start"), QStringLiteral("configuration failure prevents game-server startup"), QString::fromUtf8(trace));
            else if (direct)
                check(trace.contains("start") && !trace.contains("next:") && !trace.contains("save"),
                      QStringLiteral("unchecked preference starts directly without configuring"), QString::fromUtf8(trace));
            else
                check(trace.indexOf("ok:3") >= 0 && trace.indexOf("start") > trace.indexOf("ok:3") && trace.count("save\r\n") == 1,
                      QStringLiteral("all three confirmations precede game-server startup"), QString::fromUtf8(trace));
            // 只清理该临时目录中的专用测试进程，不处理真实服务端。
            auto quoted = [](QString path) { path.replace(QLatin1Char('\''), QStringLiteral("''")); return QLatin1Char('\'') + path + QLatin1Char('\''); };
            const QString cleanupScript = QStringLiteral(
                "$targets=@(%1,%2);foreach($n in @('GameCenter','M2Server')){foreach($p in [Diagnostics.Process]::GetProcessesByName($n)){"
                "try{if($targets -contains $p.MainModule.FileName){$p.Kill();$p.WaitForExit()}}catch{}}}")
                .arg(quoted(QDir::toNativeSeparators(controllerExe)), quoted(QDir::toNativeSeparators(engineExe)));
            QProcess cleanup;
            cleanup.start(QStringLiteral("powershell.exe"), {QStringLiteral("-NoProfile"), QStringLiteral("-Command"), cleanupScript});
            cleanup.waitForFinished(10000);
            if (existing.state() != QProcess::NotRunning) existing.waitForFinished(1000);
        }
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--startup-sequence-child")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                          QDir(app.applicationDirPath()).filePath(QStringLiteral("test-settings")));
        GameController controller;
        const bool direct = args.value(2) == QStringLiteral("direct") || args.value(2) == QStringLiteral("paths-locked") || args.value(2) == QStringLiteral("profile-three");
        controller.setAutoConfigureGameCenter(!direct);
#ifdef Q_OS_WIN
        HANDLE held = INVALID_HANDLE_VALUE;
        if (args.value(2) == QStringLiteral("paths-locked")) {
            const QString path = QDir::toNativeSeparators(QDir(app.applicationDirPath()).filePath(
                QStringLiteral("cqbb/第三套 [BLUE]/服务端/MirServer/Setup.ini")));
            held = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ, FILE_SHARE_READ,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            check(held != INVALID_HANDLE_VALUE, QStringLiteral("hold one path-replacement target against writes before startup"));
        }
#endif
        for (int index = 1; index < controller.versions().size(); ++index)
            if (controller.versions().at(index).toMap().value(QStringLiteral("id")).toString() == QStringLiteral("third"))
                controller.selectVersion(index);
        waitVersionSelection(controller);
        auto *configuration = qobject_cast<GameCenterConfigurator *>(controller.gameCenterConfiguration());
        QQmlApplicationEngine engine;
        QStringList warnings;
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) warnings << error.toString();
        });
        engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
        engine.load(QUrl(QStringLiteral("qrc:/main.qml")));
        if (!check(!engine.rootObjects().isEmpty(), QStringLiteral("load real startup status UI"))) return 1;
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        auto *startButton = findItem(window->contentItem(), QStringLiteral("startServer"));
        auto *indicator = findItem(window->contentItem(), QStringLiteral("automaticConfigurationStatus"));
        auto *row = findItem(window->contentItem(), QStringLiteral("serverLaunchRow"));
        if (!check(startButton && indicator && row, QStringLiteral("server button and configuration status share a row"))) return 1;
        QSignalSpy configured(configuration, &GameCenterConfigurator::completed);
        QSignalSpy completed(&controller, &GameController::operationFinished);
        QMetaObject::invokeMethod(startButton, "clicked");
        if (args.value(2) == QStringLiteral("snapshot")) controller.setAutoConfigureGameCenter(false);
        if (completed.isEmpty()) completed.wait(150000);
        const bool failed = args.value(2) == QStringLiteral("failed");
        check(completed.size() == 1 && completed.first().first().toBool() == !failed && !controller.busy(),
              QStringLiteral("startup reports one final result and releases busy"), controller.startStatusMessage());
        check(configured.size() == (direct ? 0 : 1),
              QStringLiteral("the startup preference controls whether configuration executes"));
        check(indicator->property("status").toInt() == (direct ? 0 : failed ? 3 : 2) && indicator->isVisible() == !direct,
              QStringLiteral("configuration success and failure are displayed beside the server start button"));
        if (!direct) {
            check(indicator->property("statusMessage").toString() ==
                      (failed ? QStringLiteral("自动配置失败") : QStringLiteral("自动配置成功")) &&
                      indicator->property("statusDetails").toString() == configuration->statusMessage() &&
                      indicator->mapToScene(QPointF()).x() >= startButton->mapToScene(QPointF(startButton->width(), 0)).x() &&
                      indicator->mapToScene(QPointF(0, indicator->height())).y() <= row->mapToScene(QPointF(0, row->height())).y() + 1,
                  QStringLiteral("configuration label, full diagnostic details and adjacent layout are correct"));
        }
        check(warnings.isEmpty(), QStringLiteral("startup status UI has no QML warnings"), warnings.join(QLatin1Char('\n')));
        if (!failed) {
            check(controller.startStatus() == 2, QStringLiteral("M2 startup succeeds after the selected preparation"));
            if (args.value(2) == QStringLiteral("paths-missing") || args.value(2) == QStringLiteral("paths-locked"))
                check(controller.pathResultStatus() == 3 &&
                          controller.pathStatus() == (args.value(2) == QStringLiteral("paths-locked") ? 2 : 3) && controller.startStatus() == 2,
                      QStringLiteral("path-replacement failure does not prevent successful GameCenter and M2 startup"), controller.pathReport());
            if (args.value(2) == QStringLiteral("profile-three"))
                check(controller.pathResultStatus() == 2 && controller.pathReplacementFiles().size() == 3 && controller.pathStatus() == 1,
                      QStringLiteral("three-file profile starts successfully without Setup.ini"));
#ifdef Q_OS_WIN
            if (held != INVALID_HANDLE_VALUE) { CloseHandle(held); held = INVALID_HANDLE_VALUE; }
#endif
            const bool closeBlocked = args.value(2) == QStringLiteral("close-blocked");
            waitAction(controller, QStringLiteral("stopGameCenter"), !closeBlocked);
            QString shutdownError;
            const QByteArray shutdownTrace = get(QDir(controller.gameCenterDir()).filePath(QStringLiteral("trace.txt")));
            const QString remaining = ProcessLauncher::runningClient(controller.gameCenterDir(),
                {QStringLiteral("GameCenter.exe")}, &shutdownError);
            if (closeBlocked)
                check(!remaining.isEmpty() && controller.stopStatus() == 3 && !controller.busy() &&
                          shutdownTrace.contains("exit:blocked") && !shutdownTrace.contains("exit:confirmed"),
                      QStringLiteral("a controller refusing normal exit reports failure and releases the UI"), controller.stopStatusMessage());
            else
                check(remaining.isEmpty() && shutdownError.isEmpty() &&
                          shutdownTrace.indexOf("exit:requested") > shutdownTrace.indexOf("stop\r\n") &&
                          shutdownTrace.contains("exit:confirmed"),
                      QStringLiteral("shutdown confirms normal GameCenter exit after stopping M2"), shutdownError);
        } else {
            QString error;
            check(ProcessLauncher::runningClient(QDir(controller.gameCenterDir()).filePath(QStringLiteral("Mir200")),
                      {QStringLiteral("M2Server.exe")}, &error).isEmpty() && controller.startStatus() == 3,
                  QStringLiteral("failed configuration leaves M2 unstarted"));
        }
#ifdef Q_OS_WIN
        if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
#endif
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--activation-wrapper")) {
        ProcessLauncher launcher;
        ServerManager server(launcher);
        QEventLoop loop;
        bool finished = false;
        const bool expected = args.value(3) == QStringLiteral("1");
        server.run(args.value(2), true, [&](const OperationResult &result) {
            check(result.success == expected && (expected || result.message.contains(QStringLiteral("激活失败"))),
                  QStringLiteral("embedded activation handling returns the correct startup status"), result.message);
            finished = true;
            loop.quit();
        });
        if (!finished) loop.exec();
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--real-gamecenter-cycle")) {
        // Explicit opt-in acceptance against the supplied real installation. No fixtures,
        // version discovery, or production configuration rewriting are involved here.
        const QString executable = QFileInfo(args.value(2)).absoluteFilePath();
        const QString evidence = args.value(3);
        if (!QFileInfo(executable).isFile() || evidence.isEmpty())
            return 2;
        ProcessLauncher launcher;
        ServerManager server(launcher);
        GameCenterConfigurator configuration(evidence);
        qint64 preparedControllerPid = 0;
        QJsonObject report{{"gameCenterPath", executable}, {"success", false}};
        auto saveReport = [&]() {
            put(QDir(evidence).filePath(QStringLiteral("cycle-result.json")), QJsonDocument(report).toJson());
        };
        auto serverAction = [&](bool starting) {
            QEventLoop loop;
            OperationResult result{false, QStringLiteral("acceptance watchdog expired")};
            bool completed = false;
            QTimer watchdog;
            watchdog.setSingleShot(true);
            QObject::connect(&watchdog, &QTimer::timeout, &loop, &QEventLoop::quit);
            const auto done = [&](const OperationResult &value) {
                result = value;
                completed = true;
                loop.quit();
            };
            if (starting)
                server.startPrepared(executable, preparedControllerPid, done);
            else
                server.run(executable, false, done);
            if (!completed) { watchdog.start(350000); loop.exec(); }
            report.insert(starting ? QStringLiteral("startup") : QStringLiteral("shutdown"),
                          QJsonObject{{"success", result.success}, {"message", result.message}});
            saveReport();
            qInfo().noquote() << (starting ? "STARTUP" : "SHUTDOWN") << result.success << result.message;
            return result.success;
        };
        QString error;
        const QString engineDir = QDir(QFileInfo(executable).absolutePath()).filePath(QStringLiteral("Mir200"));
        if (!ProcessLauncher::runningClient(engineDir, {QStringLiteral("M2Server.exe")}, &error).isEmpty() || !error.isEmpty()) {
            report.insert(QStringLiteral("error"), QStringLiteral("Start requires a stopped target engine: ") + error);
            saveReport();
            return 2;
        }
        QEventLoop opening;
        OperationResult opened{false, QStringLiteral("controller was not opened")};
        bool openingFinished = false;
        server.openController(executable, [&](const OperationResult &result, qint64 processId) {
            opened = result;
            preparedControllerPid = processId;
            openingFinished = true;
            opening.quit();
        });
        if (!openingFinished) opening.exec();
        report.insert(QStringLiteral("controllerOpened"), QJsonObject{{"success", opened.success}, {"pid", preparedControllerPid}});
        saveReport();
        if (!opened.success)
            return 1;
        QSignalSpy configured(&configuration, &GameCenterConfigurator::completed);
        configuration.configure(executable, QStringLiteral("真实 GameCenter 联合验收"), preparedControllerPid);
        if (configured.isEmpty()) configured.wait(115000);
        const bool configurationSucceeded = configured.size() == 1 && configured.first().first().toBool() &&
                                             configuration.status() == 2 && !configuration.busy();
        report.insert(QStringLiteral("configuration"), QJsonObject{
            {"success", configurationSucceeded}, {"status", configuration.status()},
            {"message", configuration.statusMessage()}});
        error.clear();
        const QString running = ProcessLauncher::runningClient(engineDir, {QStringLiteral("M2Server.exe")}, &error);
        report.insert(QStringLiteral("engineAfterConfiguration"), running);
        saveReport();
        qInfo().noquote() << "CONFIGURATION" << configurationSucceeded << configuration.statusMessage();
        // 配置失败或意外提前出现引擎时保留现场，不补发保存或启动动作。
        if (!configurationSucceeded || !running.isEmpty() || !error.isEmpty())
            return 1;
        if (!serverAction(true))
            return 1;
        if (!serverAction(false))
            return 1;
        error.clear();
        const bool stopped = ProcessLauncher::runningClient(engineDir, {QStringLiteral("M2Server.exe")}, &error).isEmpty() && error.isEmpty();
        report.insert(QStringLiteral("success"), stopped);
        report.insert(QStringLiteral("engineAbsentAfterShutdown"), stopped);
        saveReport();
        return stopped ? 0 : 1;
    }
    if (mode == QStringLiteral("--configuration-ui")) {
        QTemporaryDir settings;
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        GameController controller;
        controller.selectVersion(0);
        QQmlApplicationEngine engine;
        QStringList warnings;
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine,
                         [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) warnings << error.toString();
        });
        engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
        engine.load(QUrl(QStringLiteral("qrc:/GameStartPage.qml")));
        if (check(!engine.rootObjects().isEmpty(), QStringLiteral("load launch page independently"))) {
            auto *page = engine.rootObjects().first();
            auto *button = page->findChild<QQuickItem *>(QStringLiteral("startServer"));
            auto *indicator = page->findChild<QQuickItem *>(QStringLiteral("automaticConfigurationStatus"));
            check(button && indicator && !page->findChild<QObject *>(QStringLiteral("testGameCenterConfiguration")),
                  QStringLiteral("automatic-configuration status belongs to the server launch row without a test button"));
            check(indicator && indicator->property("status").toInt() == 0 && !indicator->isVisible(),
                  QStringLiteral("configuration status stays hidden until the automatic workflow runs"));
            check(controller.gameCenterConfiguration()->property("status").toInt() == 0,
                  QStringLiteral("configuration has an independent initial state"));
        }
        check(warnings.isEmpty(), QStringLiteral("launch page has no QML warnings"), warnings.join(QLatin1Char('\n')));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--configuration-fixture")) {
        QTemporaryDir temp;
        GameCenterConfigurator configuration(temp.path());
        QSignalSpy completed(&configuration, &GameCenterConfigurator::completed);
        const QString executable = args.value(2);
        configuration.configure(executable, QStringLiteral("隔离配置测试"));
        check(configuration.busy() && configuration.status() == 1,
              QStringLiteral("configuration exposes asynchronous busy state"));
        configuration.configure(executable, QStringLiteral("must not run twice"));
        if (completed.isEmpty()) completed.wait(110000);
        check(completed.size() == 1 && completed.first().first().toBool() &&
                  !configuration.busy() && configuration.status() == 2,
              QStringLiteral("embedded script completes exactly once and releases configuration state"),
              configuration.statusMessage());
        check(QFileInfo(QDir(temp.path()).filePath(QStringLiteral("logs/gamecenter_configuration.log"))).isFile(),
              QStringLiteral("configuration writes its independent log"));
        for (int repeat = 0; repeat < 2 && failures == 0; ++repeat) {
            completed.clear();
            configuration.configure(executable, QStringLiteral("重复配置测试"));
            if (completed.isEmpty()) completed.wait(110000);
            check(completed.size() == 1 && completed.first().first().toBool() &&
                      configuration.status() == 2 && !configuration.busy(),
                  QStringLiteral("repeat configuration reuses all native wizard pages safely"), configuration.statusMessage());
        }
        configuration.reset();
        check(configuration.status() == 0, QStringLiteral("configuration state resets for another version"));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--reuse-base-client-child")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                          QDir(app.applicationDirPath()).filePath("test-settings"));
        GameController controller;
        QSignalSpy completed(&controller, &GameController::operationFinished);
        int selected = 0;
        for (int i = 1; i < controller.versions().size(); ++i) {
            if (!controller.versions().at(i).toMap().value("selectable").toBool()) continue;
            controller.selectVersion(i);
            waitVersionSelection(controller);
            check(!controller.busy(), QStringLiteral("switching prepared versions does not start extraction"));
            ++selected;
        }
        check(selected >= 2 && completed.size() == selected, QStringLiteral("multiple versions reuse persisted original client"));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--base-client-once")) {
        QTemporaryDir temp;
        Fixture fixture(temp.path());
        fixture.setup();
        const QDir source(fixture.root.filePath("client-source"));
        for (const QString &relative : PathReplacement::targetFiles())
            put(QDir(fixture.server).filePath(relative), "Path=D:\\MirServer\\Data\\\r\n");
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
        const QDir other(QDir(fixture.registry.collectionDir()).filePath(QStringLiteral("reuseOffline")));
        put(other.filePath(QStringLiteral("MirServer/GameCenter.exe")), "fixture");
        put(other.filePath(QStringLiteral("复用合击补丁/复用合击.exe")), "fixture");
        put(other.filePath(QStringLiteral("PSERVER/登录器远程配置服务器.exe")), "fixture");
        for (const QString &relative : PathReplacement::targetFiles())
            put(other.filePath(QStringLiteral("MirServer/") + relative),
                QTextCodec::codecForName("GB18030")->fromUnicode(QStringLiteral("Path=%1\\Data\\\r\n")
                    .arg(QDir::toNativeSeparators(other.filePath(QStringLiteral("MirServer"))))));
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
        const QString componentConfig = root.filePath(QStringLiteral("Config.ini"));
        const QByteArray baseConfig = get(componentConfig);
        put(componentConfig, baseConfig + "[LoginServer]\r\nGetStart=1\r\n[SelGate]\r\nGetStart=1\r\nGateCount=1\r\n");
        inspectFailure(QStringLiteral("missing_components"));
        put(root.filePath(QStringLiteral("LoginSrv/LoginSrv.exe")), "fixture");
        inspectFailure(QStringLiteral("missing_components"));
        put(componentConfig, baseConfig + "[LoginServer]\r\nGetStart=0\r\n[SelGate]\r\nGetStart=1\r\nGateCount=0\r\n");
        QProcess noWindow;
        noWindow.start(executable, QStringList{});
        if (check(noWindow.waitForStarted(), QStringLiteral("start controller fixture without a window"))) {
            QTest::qWait(500);
            inspectFailure(QStringLiteral("controller_unavailable"));
        }
        noWindow.kill();
        noWindow.waitForFinished();
        put(componentConfig, baseConfig + "[LoginServer]\r\nGetStart=1\r\n[SelGate]\r\nGetStart=1\r\nGateCount=1\r\n");
        put(root.filePath(QStringLiteral("SelGate/SelGate.exe")), "fixture");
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
            check(completed.size() == 1 && controller.pathStatus() == 1 && controller.versionSelectionStatus() == 2,
                  QStringLiteral("extraction success is reported only after automatic path configuration"), controller.pathReport());
            selectedName = controller.selectedVersion();
            check(!selectedName.isEmpty(), QStringLiteral("extracted version becomes selected"));
        }
        GameController restored;
        check(restored.selectedVersion() == selectedName && !selectedName.isEmpty(),
              QStringLiteral("selected version persists across controller restart"));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--deleted-selection-child")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                          QDir(app.applicationDirPath()).filePath(QStringLiteral("test-settings")));
        GameController controller;
        VersionRegistry registry(app.applicationDirPath());
        QString error;
        if (!check(registry.reload(&error) && !controller.selectedVersion().isEmpty(),
                   QStringLiteral("restore the selected fixture before deleting its directory"), error)) return 1;
        QSettings preferences(QSettings::IniFormat, QSettings::UserScope,
                              QStringLiteral("AutoPy"), QStringLiteral("GameCenterControl"));
        const auto *selected = registry.find(preferences.value(QStringLiteral("combinedVersion")).toString());
        if (!check(selected != nullptr, QStringLiteral("find the selected fixture package"))) return 1;
        const QString package = selected->package;
        const QString moved = QDir(app.applicationDirPath()).filePath(QStringLiteral("removed-selected-fixture"));
        const QByteArray originalConfiguration = get(registry.configPath());
        if (!check(QDir(app.applicationDirPath()).relativeFilePath(package).startsWith(QStringLiteral("cqbb/")) &&
                   QDir().rename(package, moved), QStringLiteral("move only the selected temporary package outside cqbb"))) return 1;
        const auto restore = qScopeGuard([&] {
            QDir().rename(moved, package);
            put(registry.configPath(), originalConfiguration);
        });
        controller.reloadVersions();
        preferences.sync();
        check(controller.selectedVersion().isEmpty() && controller.versionIndex() == 0 &&
                  controller.gameCenterDir().isEmpty() && !preferences.contains(QStringLiteral("combinedVersion")),
              QStringLiteral("deleted selection resets the UI fields and persistent selected-version key"));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--reextract-child")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                          QDir(app.applicationDirPath()).filePath(QStringLiteral("test-settings")));
        GameController controller;
        const QString id = args.value(2);
        VersionRegistry registry(app.applicationDirPath());
        QString error;
        if (!check(registry.reload(&error) && registry.find(id), QStringLiteral("load isolated reextraction fixture"), error)) return 1;
        const VersionInfo original = *registry.find(id);
        const QDir package(original.package);
        const QString setup = QDir(original.serverDir).filePath(QStringLiteral("Setup.ini"));
        const QString configuration = package.filePath(VersionRegistry::pathConfigurationFileName());
        const QString archive = package.filePath(original.archives.first());
        const QByteArray configBefore = get(configuration);
        const QByteArray archiveBefore = get(archive);
        const QByteArray baseBefore = get(QDir(registry.clientDir()).filePath(QStringLiteral("data/common.wzl")));
        put(package.filePath(QStringLiteral("怪物过滤.txt")), "local monster filter must survive");
        put(package.filePath(QStringLiteral("物品过滤.txt")), "local item filter must survive");
        const QByteArray monsterBefore = get(package.filePath(QStringLiteral("怪物过滤.txt")));
        const QByteArray itemBefore = get(package.filePath(QStringLiteral("物品过滤.txt")));
        QStringList warnings;
        QQmlApplicationEngine engine;
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) warnings.append(error.toString());
        });
        engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
        engine.load(QUrl(QStringLiteral("qrc:/main.qml")));
        if (!check(!engine.rootObjects().isEmpty(), QStringLiteral("load reextraction QML interface"))) return 1;
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        auto *button = findItem(window->contentItem(), QStringLiteral("reextractVersion"));
        if (!check(button && button->isEnabled(), QStringLiteral("QML reextraction button restores enabled state"))) return 1;
        check(controller.canReextractVersion(), QStringLiteral("restored extracted version enables reextraction"));
        put(setup, "dirty configuration must be removed\r\n");
        put(package.filePath(QStringLiteral("MirServer/runtime-only.tmp")), "old generated server file");
        put(package.filePath(QStringLiteral("客户端/data/generated.tmp")), "old generated client file");
        const QString readOnlyDirectory = package.filePath(QStringLiteral("MirServer/Mir200/Envir/MonItems"));
        QDir().mkpath(readOnlyDirectory);
#ifdef Q_OS_WIN
        const QString nativeReadOnlyDirectory = QDir::toNativeSeparators(readOnlyDirectory);
        check(SetFileAttributesW(reinterpret_cast<LPCWSTR>(nativeReadOnlyDirectory.utf16()),
                                  FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY),
              QStringLiteral("reproduce ccOffline read-only MonItems directory"));
        const QString nativeClientFile = QDir::toNativeSeparators(package.filePath(QStringLiteral("客户端/data/generated.tmp")));
        check(SetFileAttributesW(reinterpret_cast<LPCWSTR>(nativeClientFile.utf16()), FILE_ATTRIBUTE_READONLY),
              QStringLiteral("prepare a read-only generated client file"));
#endif
        put(package.filePath(QStringLiteral("keep-root.txt")), "unrelated root file");
        put(package.filePath(QStringLiteral("old-unlisted-folder/subdir/old.tmp")), "stale contents outside archive manifest");
#ifdef Q_OS_WIN
        const QString hiddenRoot = QDir::toNativeSeparators(package.filePath(QStringLiteral("old-unlisted-folder")));
        check(SetFileAttributesW(reinterpret_cast<LPCWSTR>(hiddenRoot.utf16()), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM),
              QStringLiteral("prepare hidden and system leftovers outside archive manifest"));
#endif
        QSignalSpy completed(&controller, &GameController::operationFinished);
        bool verifiedBeforeExtraction = false;
        bool receivedDeleteCounts = false;
        QSignalSpy progressSignals(&controller, &GameController::preparationProgressChanged);
        QObject::connect(&controller, &GameController::preparationProgressChanged, &controller, [&] {
            bool verified = false;
            for (const QVariant &value : controller.preparationSteps()) {
                const QVariantMap item = value.toMap();
                const QString phase = item.value("phase").toString();
                if (phase == QStringLiteral("delete") && item.value("total").toLongLong() > 0)
                    receivedDeleteCounts = true;
                if (phase == QStringLiteral("verify") && item.value("status").toInt() == 2) verified = true;
                if (phase == QStringLiteral("extract") && item.value("status").toInt() == 1 && controller.busy())
                    verifiedBeforeExtraction = verified;
            }
        });
        controller.reextractVersion();
        check(controller.busy() && !controller.canReextractVersion() && !button->isEnabled(),
              QStringLiteral("reextraction disables controller and QML button while busy"));
        if (completed.isEmpty()) completed.wait(45000);
        check(!completed.isEmpty() && completed.last().first().toBool() && !controller.busy() &&
                  controller.canReextractVersion() && button->isEnabled() && controller.pathStatus() == 1 && controller.versionSelectionStatus() == 2,
              QStringLiteral("cleanup extraction and path replacement finish as one selection operation"), controller.versionSelectionMessage());
        auto *panel = findItem(window->contentItem(), QStringLiteral("versionPreparationProgress"));
        auto *verifyProgress = findItem(window->contentItem(), QStringLiteral("preparationStep-verify"));
        auto *pathProgress = findItem(window->contentItem(), QStringLiteral("preparationStep-paths"));
        check(verifiedBeforeExtraction && receivedDeleteCounts && progressSignals.size() > 6,
              QStringLiteral("live progress confirms deletion counts and zero residuals before extraction starts"));
        auto *selectionIndicator = findItem(window->contentItem(), QStringLiteral("versionSelectionIndicator"));
        check(panel && !panel->isVisible() && verifyProgress && verifyProgress->property("status").toInt() == 2 &&
                  verifyProgress->property("statusMessage").toString().contains(QStringLiteral("残留 0 项")) &&
                  pathProgress && pathProgress->property("status").toInt() == 2 && selectionIndicator &&
                  selectionIndicator->property("statusMessage").toString() == QStringLiteral("重新解压已成功"),
              QStringLiteral("successful reextraction hides progress and shows success beside the reextract button"));
        check(!get(setup).contains("dirty") && !package.exists(QStringLiteral("MirServer/runtime-only.tmp")) &&
                  !package.exists(QStringLiteral("客户端")) && !package.exists(QStringLiteral("MirServer/Mir200/Envir/MonItems")) &&
                  !package.exists(QStringLiteral("keep-root.txt")) && !package.exists(QStringLiteral("old-unlisted-folder")),
              QStringLiteral("all non-preserved root contents and generated client are removed before reextraction"));
        check(get(configuration) == configBefore && get(archive) == archiveBefore &&
                  get(package.filePath(QStringLiteral("怪物过滤.txt"))) == monsterBefore &&
                  get(package.filePath(QStringLiteral("物品过滤.txt"))) == itemBefore &&
                  get(QDir(registry.clientDir()).filePath(QStringLiteral("data/common.wzl"))) == baseBefore,
              QStringLiteral("three protected files source archive and shared client remain byte-for-byte unchanged"));
        check(controller.selectedVersion() == QStringLiteral("压缩前配置名称"),
              QStringLiteral("display name stays independent of extracted patch directory name"));
        const QByteArray readySetup = get(setup);
        put(archive, "invalid RAR");
        check(registry.reload(&error) && !registry.reextractVersion(id, &error) && get(setup) == readySetup,
              QStringLiteral("corrupt archive is rejected before any extracted files are deleted"), error);
        completed.clear();
        controller.reextractVersion();
        if (controller.busy()) completed.wait(30000);
        auto *failureDetails = findItem(window->contentItem(), QStringLiteral("preparationFailureDetails"));
        auto *failureHint = findItem(window->contentItem(), QStringLiteral("preparationFailureHint"));
        bool startedExtracting = false;
        for (const QVariant &value : controller.preparationSteps())
            startedExtracting = startedExtracting || value.toMap().value("phase").toString() == QStringLiteral("extract");
        check(!completed.isEmpty() && !completed.last().first().toBool() && panel->isVisible() && failureDetails &&
                  failureDetails->property("text").toString() == controller.preparationFailure() &&
                  controller.preparationFailure().contains(QStringLiteral("失败步骤：校验压缩包与清理范围")) &&
                  controller.preparationFailure().contains(QDir::toNativeSeparators(archive)) &&
                  controller.preparationFailure().contains(QStringLiteral("工具返回内容")) && !startedExtracting &&
                  failureHint && failureHint->isVisible() && failureHint->property("text").toString().contains(QStringLiteral("刷新版本")),
              QStringLiteral("failed validation retains full operation archive path and tool output with refresh instruction"),
              QStringLiteral("panel=%1 details=%2 equal=%3 hint=%4 extraction=%5\nBackend:\n%6\nUI:\n%7")
                  .arg(panel->isVisible()).arg(failureDetails != nullptr)
                  .arg(failureDetails && failureDetails->property("text").toString() == controller.preparationFailure())
                  .arg(failureHint && failureHint->isVisible()).arg(startedExtracting)
                  .arg(controller.preparationFailure(), failureDetails ? failureDetails->property("text").toString() : QString()));
        put(archive, archiveBefore);
#ifdef Q_OS_WIN
        const QString nativeSetup = QDir::toNativeSeparators(setup);
        const HANDLE held = CreateFileW(reinterpret_cast<LPCWSTR>(nativeSetup.utf16()), GENERIC_READ, 0,
                                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (check(held != INVALID_HANDLE_VALUE, QStringLiteral("lock one extracted fixture file"))) {
            error.clear();
            check(!registry.reextractVersion(id, &error) && package.exists(QStringLiteral("PSERVER/登录器远程配置服务器.exe")),
                  QStringLiteral("locked file rejects cleanup before deleting other archive roots"), error);
            completed.clear();
            controller.reextractVersion();
            if (controller.busy()) completed.wait(30000);
            check(!completed.isEmpty() && !completed.last().first().toBool() && panel->isVisible() &&
                      controller.preparationFailure().contains(QDir::toNativeSeparators(setup)) &&
                      controller.preparationFailure().contains(QStringLiteral("检查文件或目录的删除权限")) &&
                      controller.preparationFailure().contains(QStringLiteral("占用")),
                  QStringLiteral("failed deletion keeps the exact operation full file path and readable Windows reason"),
                  controller.preparationFailure());
            CloseHandle(held);
        }
#endif
        const QByteArray configurationBeforeRefresh = get(registry.configPath());
        put(registry.configPath(), "invalid JSON for refresh-close verification");
        controller.reloadVersions();
        check(!panel->isVisible() && controller.preparationFailure().isEmpty() && controller.preparationSteps().isEmpty(),
              QStringLiteral("refresh always closes failure details even when version configuration reload fails"));
        put(registry.configPath(), configurationBeforeRefresh);
        controller.reloadVersions();
        put(package.filePath(QStringLiteral(".autopy-reextract.json")), "{\"state\":\"extracting\"}");
        put(setup, "incomplete extraction");
        put(package.filePath(QStringLiteral("outside-archive-after-interruption.tmp")), "must be deleted before retry");
        check(registry.reload(&error) && registry.find(id)->awaitingExtraction,
              QStringLiteral("interrupted reextraction remains pending after restart"));
        error.clear();
        check(registry.extractVersion(id, &error) && !get(setup).contains("incomplete") &&
                  !package.exists(QStringLiteral(".autopy-reextract.json")) &&
                  !package.exists(QStringLiteral("outside-archive-after-interruption.tmp")) && get(configuration) == configBefore,
              QStringLiteral("retry overwrites incomplete extraction and retains configured display name"), error);
        put(package.filePath(QStringLiteral(".autopy-reextract.json")), "{\"state\":\"cleaning\"}");
        put(package.filePath(QStringLiteral("MirServer/interrupted-cleanup.tmp")), "must be removed before extraction");
        check(registry.reload(&error) && registry.extractVersion(id, &error) &&
                  !package.exists(QStringLiteral("MirServer/interrupted-cleanup.tmp")),
              QStringLiteral("interrupted cleanup is completed before retrying extraction"), error);
        controller.reloadVersions();
        check(!controller.canReextractVersion(), QStringLiteral("unconfigured restored paths keep button disabled"));
        controller.selectVersion(controller.versionIndex());
        if (controller.busy()) completed.wait(30000);
        check(controller.canReextractVersion(), QStringLiteral("successful path configuration enables reextraction again"));
        check(!controller.reextractOperation() && selectionIndicator->property("statusMessage").toString() == QStringLiteral("路径替换成功"),
              QStringLiteral("ordinary version selection retains its own success message"));
        controller.selectVersion(0);
        check(!controller.canReextractVersion() && !button->isEnabled(), QStringLiteral("clearing selected version disables reextraction"));
        check(warnings.isEmpty(), QStringLiteral("reextraction QML bindings have no runtime warnings"), warnings.join(QLatin1Char('\n')));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--delete-version-child")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                          QDir(app.applicationDirPath()).filePath(QStringLiteral("test-settings")));
        GameController controller;
        const QString id = args.value(2);
        const auto select = [&] {
            for (int i = 1; i < controller.versions().size(); ++i)
                if (controller.versions().at(i).toMap().value("id").toString() == id) { controller.selectVersion(i); break; }
            waitVersionSelection(controller);
        };
        select();
        VersionRegistry registry(app.applicationDirPath());
        QString error;
        if (!check(registry.reload(&error) && registry.find(id), QStringLiteral("load isolated deletion fixture"), error)) return 1;
        const VersionInfo version = *registry.find(id);
        const QDir package(version.package);
        auto *deletion = qobject_cast<VersionDeletionManager *>(controller.versionDeletion());
        QQmlApplicationEngine engine;
        QStringList warnings;
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine, [&](const QList<QQmlError> &errors) {
            for (const auto &item : errors) warnings.append(item.toString());
        });
        engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
        engine.load(QUrl(QStringLiteral("qrc:/main.qml")));
        if (!check(deletion && !engine.rootObjects().isEmpty(), QStringLiteral("load independent deletion controller and UI"))) return 1;
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        auto *button = findItem(window->contentItem(), QStringLiteral("deleteVersion"));
        auto *indicator = findItem(window->contentItem(), QStringLiteral("versionSelectionIndicator"));
        auto *panel = findItem(window->contentItem(), QStringLiteral("versionPreparationProgress"));
        check(button && button->isEnabled() && controller.canDeleteVersion(), QStringLiteral("extracted version enables delete button"));
        auto *confirmation = window->findChild<QObject *>(QStringLiteral("deleteVersionConfirmation"));
        if (!check(confirmation != nullptr, QStringLiteral("deletion confirmation uses the existing dialog component"))) return 1;
        const QByteArray setupBeforeConfirmation = get(QDir(version.serverDir).filePath(QStringLiteral("Setup.ini")));
        QMetaObject::invokeMethod(button, "clicked");
        check(confirmation->property("visible").toBool() && !controller.busy() && deletion->status() == 0 &&
                  confirmation->property("message").toString().contains(controller.selectedVersion()) &&
                  get(QDir(version.serverDir).filePath(QStringLiteral("Setup.ini"))) == setupBeforeConfirmation,
              QStringLiteral("clicking delete only opens a confirmation for the selected version"));
        QMetaObject::invokeMethod(confirmation, "close");
        QMetaObject::invokeMethod(confirmation, "cancelled");
        check(!controller.busy() && deletion->status() == 0 &&
                  get(QDir(version.serverDir).filePath(QStringLiteral("Setup.ini"))) == setupBeforeConfirmation,
              QStringLiteral("cancelling or closing the confirmation never deletes files"));
        QMetaObject::invokeMethod(button, "clicked");
        controller.selectVersion(0);
        QMetaObject::invokeMethod(confirmation, "confirmed");
        check(!controller.busy() && deletion->status() == 0 &&
                  get(QDir(version.serverDir).filePath(QStringLiteral("Setup.ini"))) == setupBeforeConfirmation,
              QStringLiteral("stale confirmation cannot delete a different selected version"));
        select();
        put(package.filePath(QStringLiteral("客户端/data/old.tmp")), "old standalone client");
        put(package.filePath(QStringLiteral("unlisted/nested/old.tmp")), "unlisted old contents");
        const QString archive = package.filePath(version.archives.first());
        const QByteArray originalArchive = get(archive);
        put(archive, "corrupt source archive must never be opened by deletion");
        QMap<QString, QByteArray> protectedFiles;
        for (const QString &name : {QStringLiteral("path_replacement.json"), QStringLiteral("怪物过滤.txt"), QStringLiteral("物品过滤.txt"), version.archives.first()})
            protectedFiles.insert(name, get(package.filePath(name)));
        const QString pathLog = QDir(app.applicationDirPath()).filePath(QStringLiteral("logs/path_replacement.log"));
        const QByteArray pathsBefore = get(pathLog);
        const QByteArray baseBefore = get(QDir(registry.clientDir()).filePath(QStringLiteral("data/common.wzl")));
        QSignalSpy selectionOperations(&controller, &GameController::operationFinished);
        QMetaObject::invokeMethod(button, "clicked");
        QMetaObject::invokeMethod(confirmation, "confirmed");
        check(controller.busy() && deletion->busy() && !button->isEnabled(), QStringLiteral("deletion has an independent busy lifecycle"));
        QElapsedTimer timer;
        timer.start();
        while (controller.busy() && timer.elapsed() < 30000) QTest::qWait(20);
        check(!controller.busy() && deletion->status() == 2 && !controller.canDeleteVersion() && !controller.canReextractVersion(),
              QStringLiteral("deletion stops after cleanup and disables actions for unpacked contents"), deletion->failureDetails());
        QStringList remaining;
        check(VersionPackageCleaner::listRemovable(package.absolutePath(), &remaining, &error) && remaining.isEmpty() &&
                  !package.exists(QStringLiteral("MirServer")) && !package.exists(QStringLiteral("客户端")),
              QStringLiteral("delete removes all unpacked and generated client contents"), error);
        bool preserved = true;
        for (auto it = protectedFiles.cbegin(); it != protectedFiles.cend(); ++it)
            preserved = preserved && get(package.filePath(it.key())) == it.value();
        check(preserved && get(QDir(registry.clientDir()).filePath(QStringLiteral("data/common.wzl"))) == baseBefore,
              QStringLiteral("delete preserves three local files archive and shared client byte-for-byte"));
        bool extracted = false;
        for (const QVariant &step : deletion->steps())
            extracted = extracted || step.toMap().value("phase").toString() == QStringLiteral("extract");
        check(!extracted && selectionOperations.isEmpty() && get(pathLog) == pathsBefore,
              QStringLiteral("deletion never starts extraction version selection or path replacement"));
        check(indicator->property("statusMessage").toString() == QStringLiteral("删除版本已成功") && !panel->isVisible(),
              QStringLiteral("deletion shows its own success message and hides completed progress"));
        check(controller.versions().at(controller.versionIndex()).toMap().value("name").toString().contains(QStringLiteral("待解压")),
              QStringLiteral("delete refreshes the selected package to awaiting extraction without selecting it"));
        put(archive, originalArchive);
        select();
        check(deletion->status() == 0 && controller.canDeleteVersion() && controller.canReextractVersion() && controller.pathStatus() == 1,
              QStringLiteral("explicit selection restores extracted contents and preserves reextraction availability"));
#ifdef Q_OS_WIN
        const QString setup = QDir::toNativeSeparators(QDir(version.serverDir).filePath(QStringLiteral("Setup.ini")));
        const HANDLE held = CreateFileW(reinterpret_cast<LPCWSTR>(setup.utf16()), GENERIC_READ, 0,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (check(held != INVALID_HANDLE_VALUE, QStringLiteral("lock a file for deletion failure verification"))) {
            controller.deleteVersion();
            timer.restart();
            while (controller.busy() && timer.elapsed() < 30000) QTest::qWait(20);
            check(deletion->status() == 3 && panel->isVisible() && deletion->failureDetails().contains(setup) &&
                      deletion->failureDetails().contains(QStringLiteral("占用")) && package.exists(QStringLiteral("MirServer/GameCenter.exe")),
                  QStringLiteral("deletion failure retains its exact operation path and reason without extracting"), deletion->failureDetails());
            CloseHandle(held);
        }
#endif
        controller.reloadVersions();
        check(deletion->status() == 0 && !panel->isVisible() && controller.canDeleteVersion(),
              QStringLiteral("refresh dismisses deletion failure independently"));
        const auto forbidden = VersionPackageCleaner(app.applicationDirPath()).clear(registry.clientDir());
        check(!forbidden.success && get(QDir(registry.clientDir()).filePath(QStringLiteral("data/common.wzl"))) == baseBefore,
              QStringLiteral("cleaner rejects deleting the shared original-client directory"));
        put(package.filePath(QStringLiteral(".autopy-package-cleanup.json")), "{\"state\":\"cleaning\"}");
        put(package.filePath(QStringLiteral("unfinished-deletion.tmp")), "interrupted cleanup residue");
        controller.reloadVersions();
        check(!controller.canReextractVersion() && controller.canDeleteVersion(),
              QStringLiteral("interrupted deletion is detected without running extraction"));
        select();
        check(controller.pathStatus() == 1 && controller.canReextractVersion() &&
                  !package.exists(QStringLiteral("unfinished-deletion.tmp")) &&
                  !package.exists(QStringLiteral(".autopy-package-cleanup.json")),
              QStringLiteral("explicit selection safely recovers an interrupted deletion using the ordinary extraction flow"));
        check(warnings.isEmpty(), QStringLiteral("deletion QML has no layout or binding warnings"), warnings.join(QLatin1Char('\n')));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--cleanup-uac-child")) {
#ifdef Q_OS_WIN
        VersionRegistry registry(app.applicationDirPath());
        QString error;
        if (!check(registry.reload(&error) && registry.find(args.value(2)), QStringLiteral("load isolated UAC fixture"), error)) return 1;
        const VersionInfo version = *registry.find(args.value(2));
        const QDir package(version.package);
        const QString restricted = package.filePath(QStringLiteral("permission-test"));
        const QString leaf = QDir(restricted).filePath(QStringLiteral("protected.tmp"));
        put(leaf, "requires administrator DELETE permission");
        const QByteArray setupBefore = get(QDir(version.serverDir).filePath(QStringLiteral("Setup.ini")));
        const QString account = QString::fromLocal8Bit(qgetenv("USERDOMAIN")) + QLatin1Char('\\') +
                                QString::fromLocal8Bit(qgetenv("USERNAME"));
        const auto acl = [&](const QStringList &options) {
            QProcess process;
            process.start(QStringLiteral("icacls.exe"), options);
            return process.waitForFinished(15000) && process.exitCode() == 0;
        };
        const auto restoreAcl = qScopeGuard([&] {
            if (QFileInfo::exists(restricted)) acl({restricted, QStringLiteral("/reset"), QStringLiteral("/T"), QStringLiteral("/C")});
        });
        if (!check(acl({restricted, QStringLiteral("/inheritance:r"), QStringLiteral("/grant:r"),
                        account + QStringLiteral(":(OI)(CI)(RX,W)"), QStringLiteral("*S-1-5-32-544:(OI)(CI)F"),
                        QStringLiteral("*S-1-5-18:(OI)(CI)F")}),
                   QStringLiteral("restrict DELETE only inside the isolated permission fixture"))) return 1;
        const QString native = QDir::toNativeSeparators(leaf);
        const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ | DELETE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        const DWORD denied = GetLastError();
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        if (!check(handle == INVALID_HANDLE_VALUE && denied == ERROR_ACCESS_DENIED,
                   QStringLiteral("normal process is genuinely denied DELETE before requesting UAC"))) return 1;
        bool administratorGranted = false;
        bool administratorDeletionReported = false;
        bool administratorVerificationReported = false;
        registry.setProgressCallback([&](const QString &phase, const QString &, int status, qint64, qint64 total) {
            if (phase == QStringLiteral("authorization") && status == 2) administratorGranted = true;
            if (administratorGranted && phase == QStringLiteral("delete") && status == 2 && total > 0)
                administratorDeletionReported = true;
            if (administratorGranted && phase == QStringLiteral("verify") && status == 2)
                administratorVerificationReported = true;
        });
        const bool success = registry.reextractVersion(version.id, &error);
        if (args.value(3) == QStringLiteral("cancel")) {
            check(!success && error.contains(QStringLiteral("取消")) && QFileInfo::exists(leaf) &&
                      get(QDir(version.serverDir).filePath(QStringLiteral("Setup.ini"))) == setupBefore,
                  QStringLiteral("cancelled UAC preserves existing content and never starts extraction"), error);
        } else {
            check(success && !QFileInfo::exists(restricted) && !package.exists(QStringLiteral(".autopy-reextract.json")),
                  QStringLiteral("accepted UAC cleans restricted contents then completes extraction"), error);
            check(administratorDeletionReported && administratorVerificationReported,
                  QStringLiteral("administrator child forwards actual deletion and verification progress to caller"));
        }
#endif
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--registry-archives")) {
        QTemporaryDir temp;
        VersionRegistry registry(temp.path());
        const QDir collection(registry.collectionDir());
        const QStringList names = {QStringLiteral("ccOffline"), QStringLiteral("qhOffline"),
            QStringLiteral("slOffline"), QStringLiteral("mzOffline"), QStringLiteral("ltOffline")};
        for (const QString &name : names)
            put(collection.filePath(name + QStringLiteral("/版本.rar")), "fixture");
        const auto namedConfig = [](const QString &name) {
            return QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"displayName", name},
                {"files", QJsonArray::fromStringList(VersionInfo::defaultPathFiles())}}).toJson();
        };
        put(collection.filePath(QStringLiteral("ccOffline/path_replacement.json")), namedConfig(QStringLiteral("配置中的璀璨合击")));
        QString error;
        check(registry.reload(&error) && registry.choices().size() == 6,
              QStringLiteral("discover all five archive-only packages without a config"), error);
        check(registry.choices().at(1).toMap().value("name").toString() == QStringLiteral("配置中的璀璨合击（待解压）"),
              QStringLiteral("archive-only display name comes from path configuration before extraction"));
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
        put(collection.filePath(QStringLiteral("newOffline/版本.rar")), "fixture");
        put(collection.filePath(QStringLiteral("newOffline/path_replacement.json")), namedConfig(QStringLiteral("压缩前配置名称")));
        check(restarted.reload(&error) && restarted.choices().size() == 7,
              QStringLiteral("refresh discovers and persists later packages"), error);
        QString id;
        for (const QVariant &choice : restarted.choices()) {
            const auto *candidate = restarted.find(choice.toMap().value("id").toString());
            if (candidate && candidate->package == collection.filePath(QStringLiteral("newOffline")))
                id = candidate->id;
        }
        if (!check(!id.isEmpty(), QStringLiteral("find newly discovered English Offline package"))) return 1;
        check(!restarted.extractVersion(id, &error), QStringLiteral("corrupt archive reports extraction failure"));
        const QDir source(QDir(temp.path()).filePath(QStringLiteral("压缩源")));
        put(source.filePath(QStringLiteral("MirServer/GameCenter.exe")), "fixture");
        put(source.filePath(QStringLiteral("PSERVER/登录器远程配置服务器.exe")), "fixture");
        put(source.filePath(QStringLiteral("新增合击补丁/实际登录器.exe")), "fixture");
        put(source.filePath(QStringLiteral("path_replacement.json")), namedConfig(QStringLiteral("压缩包内旧名称")));
        put(source.filePath(QStringLiteral("怪物过滤.txt")), "archived monster filter must not replace local changes");
        put(source.filePath(QStringLiteral("物品过滤.txt")), "archived item filter must not replace local changes");
        for (const QString &relative : PathReplacement::targetFiles())
            put(source.filePath(QStringLiteral("MirServer/") + relative), "Path=D:\\MirServer\\Data\\\r\n");
        const QString archive = collection.filePath(QStringLiteral("newOffline/完整.rar"));
        QFile::remove(collection.filePath(QStringLiteral("newOffline/版本.rar")));
        QProcess rar;
        rar.setWorkingDirectory(source.absolutePath());
        rar.start(QStringLiteral("C:/Program Files/WinRAR/Rar.exe"), {"a", "-r", archive, "*"});
        check(rar.waitForFinished(30000) && rar.exitCode() == 0, QStringLiteral("create real RAR fixture"));
        const QDir clientSource(QDir(temp.path()).filePath(QStringLiteral("原始客户端源")));
        put(clientSource.filePath("data/common.wzl"), "original assets");
        put(clientSource.filePath("Map/0.map"), "original map");
        QDir().mkpath(registry.clientDir());
        rar.setWorkingDirectory(clientSource.absolutePath());
        rar.start(QStringLiteral("C:/Program Files/WinRAR/Rar.exe"),
                  {"a", "-r", QDir(registry.clientDir()).filePath(QStringLiteral("客户端_原始.rar")), "*"});
        check(rar.waitForFinished(30000) && rar.exitCode() == 0, QStringLiteral("create simultaneous original-client RAR"));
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
        check(version && version->issues.isEmpty() && version->clientExe == QStringLiteral("实际登录器.exe") &&
                  version->name == QStringLiteral("压缩前配置名称") && version->serverDir == collection.filePath("newOffline/MirServer"),
              QStringLiteral("extraction keeps configured display name and resolves direct MirServer without changing the ID"));
        check(restarted.extractVersion(id, &error), QStringLiteral("already extracted package is reused"), error);
        VersionRegistry finalReload(temp.path());
        check(finalReload.reload(&error) && finalReload.find(id) && finalReload.find(id)->issues.isEmpty(),
              QStringLiteral("extracted paths persist after restart"), error);
        child.start(runner, {QStringLiteral("--reextract-child"), id});
        const bool reextracted = child.waitForFinished(90000);
        const QString reextractOutput = QString::fromLocal8Bit(child.readAllStandardError());
        qInfo().noquote() << reextractOutput;
        check(reextracted && child.exitCode() == 0, QStringLiteral("reextraction lifecycle and failure isolation"), reextractOutput);
        child.start(runner, {QStringLiteral("--delete-version-child"), id});
        const bool deleted = child.waitForFinished(90000);
        const QString deletionOutput = QString::fromLocal8Bit(child.readAllStandardError());
        qInfo().noquote() << deletionOutput;
        check(deleted && child.exitCode() == 0, QStringLiteral("independent deletion lifecycle and reextraction regression"), deletionOutput);
        if (args.contains(QStringLiteral("--cleanup-uac"))) {
            child.start(runner, {QStringLiteral("--cleanup-uac-child"), id, args.value(3)});
            const bool elevated = child.waitForFinished(180000);
            const QString output = QString::fromLocal8Bit(child.readAllStandardError());
            qInfo().noquote() << output;
            check(elevated && child.exitCode() == 0, QStringLiteral("real UAC permission handling"), output);
        }
        if (!args.value(2).isEmpty() && !args.value(2).startsWith(QStringLiteral("--"))) {
            VersionRegistry actual(args.value(2));
            check(actual.reload(&error) && actual.choices().size() >= 6,
                  QStringLiteral("actual executable directory retains configured versions and discovers Offline packages"), error);
            for (const QVariant &row : actual.choices()) qInfo().noquote() << row.toMap().value("name").toString();
        }
        return failures ? 1 : 0;
    }
    const QDir fixtureDirectory(app.applicationDirPath());
    const bool desktopFixture = fixtureDirectory.exists(QStringLiteral(".autopy-shell-probe"));
    if (desktopFixture || QFileInfo(app.applicationFilePath()).fileName() == QStringLiteral("AutoPyProcessFixture.exe")) {
        QTimer desktopStop;
        if (desktopFixture) {
            QString parentName;
#ifdef Q_OS_WIN
            DWORD parentId = 0;
            const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snapshot != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W entry{};
                entry.dwSize = sizeof(entry);
                if (Process32FirstW(snapshot, &entry)) do {
                    if (entry.th32ProcessID == GetCurrentProcessId()) parentId = entry.th32ParentProcessID;
                } while (Process32NextW(snapshot, &entry));
                if (Process32FirstW(snapshot, &entry)) do {
                    if (entry.th32ProcessID == parentId) parentName = QString::fromWCharArray(entry.szExeFile);
                } while (Process32NextW(snapshot, &entry));
                CloseHandle(snapshot);
            }
#endif
            put(fixtureDirectory.filePath(QStringLiteral("desktop-launch.json")), QJsonDocument(QJsonObject{
                {"pid", QString::number(app.applicationPid())}, {"parentName", parentName},
                {"directory", QDir::currentPath()}, {"arguments", QJsonArray::fromStringList(args.mid(1))},
                {"parentEnvironment", qEnvironmentVariable("AUTOPY_CLIENT_PARENT_ONLY")}}).toJson());
            QObject::connect(&desktopStop, &QTimer::timeout, &app, [&] {
                if (fixtureDirectory.exists(QStringLiteral("desktop-stop.flag"))) app.quit();
            });
            desktopStop.start(100);
        }
#ifdef Q_OS_WIN
        // 测试进程不保留控制台窗口，避免控制台关闭信号干扰隔离测试。
        FreeConsole();
#endif
        QTimer::singleShot(120000, &app, &QCoreApplication::quit);
        return app.exec();
    }
    if (mode == QStringLiteral("--real-filter-files")) {
        const QDir root(QFileInfo(args.value(2)).absoluteFilePath());
        const QString itemPath = root.filePath(QStringLiteral("物品过滤.txt"));
        const QString monsterPath = root.filePath(QStringLiteral("怪物过滤.txt"));
        const QByteArray itemBytes = get(itemPath);
        const QByteArray monsterBytes = get(monsterPath);
        LaunchToolsManager tools(app.applicationDirPath());
        auto wait = [&] {
            QElapsedTimer clock;
            clock.start();
            while (tools.busy() && clock.elapsed() < 20000) QTest::qWait(25);
        };
        const auto cleanup = qScopeGuard([&] {
            wait();
            tools.closeFilters([](const OperationResult &) {});
            wait();
        });
        tools.toggleItemFilter(root.absolutePath());
        wait();
        check(tools.itemFilterOpen(), QStringLiteral("open the actual selected version item filter"), tools.message());
        tools.toggleMonsterFilter(root.absolutePath());
        wait();
        check(tools.itemFilterOpen() && tools.monsterFilterOpen(), QStringLiteral("open both actual version filter files"), tools.message());
        tools.toggleItemFilter(root.absolutePath());
        wait();
        check(!tools.itemFilterOpen() && tools.monsterFilterOpen(), QStringLiteral("close only the actual item filter"));
        tools.closeFilters([](const OperationResult &) {});
        wait();
        check(!tools.hasOpenFilters(), QStringLiteral("both actual editors close normally"), tools.message());
        check(get(itemPath) == itemBytes && get(monsterPath) == monsterBytes,
              QStringLiteral("actual filter contents and encodings remain byte-for-byte unchanged"));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--launch-tools")) {
        QTemporaryDir temporary(QDir::temp().filePath(QStringLiteral("AutoPy 启动工具 [验收]-XXXXXX")));
        Fixture fixture(temporary.path());
        fixture.setup();
        put(QDir(fixture.client).filePath(QStringLiteral("Data/common.wzl")), "public data");
        put(QDir(fixture.client).filePath(QStringLiteral("Map/0.map")), "public map");
        QJsonObject configuration = QJsonDocument::fromJson(get(fixture.registry.configPath())).object();
        QJsonArray versions = configuration.value("versions").toArray();
        QJsonObject other = versions.last().toObject();
        other.insert("id", "other");
        other.insert("name", QStringLiteral("另一个版本"));
        other.insert("packageDir", "otherOffline");
        other.insert("serverDir", "MirServer");
        versions.append(other);
        configuration.insert("versions", versions);
        put(fixture.registry.configPath(), QJsonDocument(configuration).toJson());
        const QStringList packages{QDir(fixture.registry.collectionDir()).filePath(QStringLiteral("第三套 [BLUE]")),
                                   QDir(fixture.registry.collectionDir()).filePath(QStringLiteral("otherOffline"))};
        for (int i = 0; i < packages.size(); ++i) {
            const QDir package(packages.at(i));
            const QString server = package.filePath(i == 0 ? QStringLiteral("服务端/MirServer") : QStringLiteral("MirServer"));
            put(QDir(server).filePath(QStringLiteral("GameCenter.exe")), "fixture");
            put(package.filePath(QStringLiteral("补丁/客户端.exe")), "invalid executable fixture");
            put(package.filePath(QStringLiteral("登录器/配置器.exe")), "invalid remote fixture");
            for (const QString &file : PathReplacement::targetFiles())
                put(QDir(server).filePath(file), QTextCodec::codecForName("GB18030")->fromUnicode(
                    QStringLiteral("[GameConf]\r\nGameDirectory=%1\\\r\nPath=%1\\Data\\\r\n").arg(QDir::toNativeSeparators(server))));
            put(package.filePath(QStringLiteral("物品过滤.txt")), QTextCodec::codecForName("GB18030")->fromUnicode(
                QStringLiteral("版本%1物品\r\n金牛战甲\r\n").arg(i)));
            put(package.filePath(QStringLiteral("怪物过滤.txt")), QByteArray::fromHex("fffe") + QTextCodec::codecForName("UTF-16LE")->fromUnicode(
                QStringLiteral("版本%1怪物\r\n祖玛教主\r\n").arg(i)));
        }
        const QByteArray binary = get(app.applicationFilePath());
        put(QDir(fixture.registry.collectionDir()).filePath(QStringLiteral("GMV17.exe")), binary);
        put(QDir(fixture.registry.collectionDir()).filePath(QStringLiteral(".autopy-shell-probe")), "GM fixture");
        const QString runner = fixture.root.filePath(QStringLiteral("AutoPyIntegration.exe"));
        put(runner, binary);
        QProcess child;
        child.start(runner, {QStringLiteral("--launch-tools-child")});
        const bool finished = child.waitForFinished(150000);
        const QString output = QString::fromLocal8Bit(child.readAllStandardError());
        check(finished && child.exitCode() == 0,
              QStringLiteral("launch tools and native text editors in isolated versions"), output);
        qInfo().noquote() << output;
        qInfo().noquote() << child.readAllStandardOutput();
        return failures ? 1 : 0;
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
        const bool finished = child.waitForFinished(120000);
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
        const QDir package(QDir(f.registry.collectionDir()).filePath(QStringLiteral("newOffline")));
        const QString discovered = package.filePath(QStringLiteral("MirServer"));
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
    if (mode == QStringLiteral("--desktop-client-launch")) {
        desktopClientLaunch(args.value(2));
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
    if (mode == QStringLiteral("--launch-tools-child")) {
        auto *tools = qobject_cast<LaunchToolsManager *>(controller.launchTools());
        QStringList warnings;
        QQmlApplicationEngine engine;
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) warnings.append(error.toString());
        });
        engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
        engine.load(QUrl(QStringLiteral("qrc:/main.qml")));
        if (!check(tools && !engine.rootObjects().isEmpty(), QStringLiteral("load launch tools UI"))) return 1;
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        auto *item = findItem(window->contentItem(), QStringLiteral("itemFilter"));
        auto *monster = findItem(window->contentItem(), QStringLiteral("monsterFilter"));
        auto *gm = findItem(window->contentItem(), QStringLiteral("gmAssistant"));
        auto *dialog = window->findChild<QObject *>(QStringLiteral("resultDialog"));
        if (!check(item && monster && gm && dialog, QStringLiteral("all tool buttons and result dialog exist"))) return 1;
        auto wait = [&](const std::function<bool()> &busy) {
            QElapsedTimer clock;
            clock.start();
            while (busy() && clock.elapsed() < 20000) QTest::qWait(25);
            QTest::qWait(50);
        };
        auto select = [&](const QString &id) {
            for (int i = 0; i < controller.versions().size(); ++i)
                if (controller.versions().at(i).toMap().value("id").toString() == id) { controller.selectVersion(i); break; }
            wait([&] { return controller.busy(); });
        };
        LaunchToolsManager unrelated(app.applicationDirPath());
        const QDir unrelatedRoot(QDir(app.applicationDirPath()).filePath(QStringLiteral("unrelated editor")));
        put(unrelatedRoot.filePath(QStringLiteral("物品过滤.txt")), "unrelated editor stays open");
        unrelated.toggleItemFilter(unrelatedRoot.absolutePath());
        wait([&] { return unrelated.busy(); });
        check(unrelated.itemFilterOpen(), QStringLiteral("prepare an unrelated editor"), unrelated.message());
        const auto cleanup = qScopeGuard([&] {
            wait([&] { return tools->busy(); });
            tools->closeFilters([](const OperationResult &) {});
            wait([&] { return tools->busy(); });
            unrelated.closeFilters([](const OperationResult &) {});
            wait([&] { return unrelated.busy(); });
            put(QDir(app.applicationDirPath()).filePath(QStringLiteral("cqbb/desktop-stop.flag")), "stop GM fixture");
            QTest::qWait(300);
        });
        select(QStringLiteral("third"));
        check(controller.selectedVersion() == QStringLiteral("第三套"), QStringLiteral("select first version for its own filter files"));
        const QDir package(QDir(app.applicationDirPath()).filePath(QStringLiteral("cqbb/第三套 [BLUE]")));
        const QByteArray originalItem = get(package.filePath(QStringLiteral("物品过滤.txt")));
        const QByteArray originalMonster = get(package.filePath(QStringLiteral("怪物过滤.txt")));
        QMetaObject::invokeMethod(item, "clicked");
        wait([&] { return controller.busy(); });
        QMetaObject::invokeMethod(monster, "clicked");
        wait([&] { return controller.busy(); });
        check(tools->itemFilterOpen() && tools->monsterFilterOpen() &&
                  item->property("text").toString() == QStringLiteral("关闭物品过滤文件") &&
                  monster->property("text").toString() == QStringLiteral("关闭怪物过滤文件"),
              QStringLiteral("both editors open and buttons become close actions"), tools->message());
        auto color = [](QQuickItem *button) { return button->property("background").value<QObject *>()->property("color").value<QColor>(); };
        check(color(item) == QColor("#CE5267") && color(monster) == QColor("#CE5267"), QStringLiteral("open file buttons have red backgrounds"));
        QMetaObject::invokeMethod(item, "clicked");
        wait([&] { return controller.busy(); });
        check(!tools->itemFilterOpen() && tools->monsterFilterOpen() && unrelated.itemFilterOpen() && color(item) == QColor("#1C9B79"),
              QStringLiteral("closing one file restores its green button and preserves other editors"));
        QMetaObject::invokeMethod(item, "clicked");
        wait([&] { return controller.busy(); });
        select(QStringLiteral("other"));
        check(controller.selectedVersion() == QStringLiteral("另一个版本") && !tools->hasOpenFilters() && unrelated.itemFilterOpen() &&
                  item->property("text").toString() == QStringLiteral("打开物品过滤文件") &&
                  monster->property("text").toString() == QStringLiteral("打开怪物过滤文件"),
              QStringLiteral("version change closes both old files and resets both buttons"));
        check(get(package.filePath(QStringLiteral("物品过滤.txt"))) == originalItem &&
                  get(package.filePath(QStringLiteral("怪物过滤.txt"))) == originalMonster,
              QStringLiteral("GB18030 and UTF-16 files retain their original bytes"));
        QMetaObject::invokeMethod(item, "clicked");
        wait([&] { return controller.busy(); });
        QString wanted = QDir::toNativeSeparators(QDir(app.applicationDirPath()).filePath(QStringLiteral("cqbb/otherOffline/物品过滤.txt")));
        wanted.replace(QLatin1Char('\''), QStringLiteral("''"));
        QProcess commandLine;
        commandLine.start(QStringLiteral("powershell.exe"), {QStringLiteral("-NoProfile"), QStringLiteral("-Command"),
            QStringLiteral("@(Get-CimInstance Win32_Process -Filter \"Name='notepad.exe'\" | Where-Object {$_.CommandLine.Contains('%1')}).Count").arg(wanted)});
        check(commandLine.waitForFinished(15000) && commandLine.readAllStandardOutput().trimmed() == "1" && tools->itemFilterOpen(),
              QStringLiteral("new version opens its own file in a dedicated notepad process"));
        tools->closeFilters([](const OperationResult &) {});
        wait([&] { return tools->busy(); });
        select(QStringLiteral("third"));
        QFile::remove(package.filePath(QStringLiteral("怪物过滤.txt")));
        controller.toggleMonsterFilter();
        check(!tools->monsterFilterOpen() && tools->status() == 3 && tools->message().contains(QStringLiteral("怪物过滤.txt")),
              QStringLiteral("missing filter is reported without creating an empty file"));
        controller.versionClientStarted(QStringLiteral("synthetic success"));
        controller.operationFinished(false, QStringLiteral("启动客户端失败"), QStringLiteral("synthetic failure"));
        QTest::qWait(50);
        check(!dialog->property("visible").toBool(), QStringLiteral("client result signals never display a popup"));
        select(QString());
        controller.startClient();
        check(controller.versionClientStatus() == 3 && !dialog->property("visible").toBool(),
              QStringLiteral("missing client selection reports a red inline failure"));
        QMetaObject::invokeMethod(gm, "clicked");
        wait([&] { return controller.busy(); });
        const QDir collection(QDir(app.applicationDirPath()).filePath(QStringLiteral("cqbb")));
        const QJsonObject firstGm = QJsonDocument::fromJson(get(collection.filePath(QStringLiteral("desktop-launch.json")))).object();
        check(tools->status() == 2 && !firstGm.value("pid").toString().isEmpty(), QStringLiteral("GM helper starts from the executable cqbb directory"), tools->message());
        QMetaObject::invokeMethod(gm, "clicked");
        wait([&] { return controller.busy(); });
        check(!dialog->property("visible").toBool() && tools->message().contains(QStringLiteral("已经打开了GM充值助手")) &&
                  QJsonDocument::fromJson(get(collection.filePath(QStringLiteral("desktop-launch.json")))).object().value("pid") == firstGm.value("pid"),
              QStringLiteral("repeat GM click shows inline text without a popup or second process"));
        QMetaObject::invokeMethod(dialog, "close");
        window->resize(650, 400);
        QTest::qWait(100);
        check(warnings.isEmpty(), QStringLiteral("launch tools layout has no QML runtime warnings"), warnings.join(QLatin1Char('\n')));
        return failures ? 1 : 0;
    }
    if (mode == QStringLiteral("--ui") || mode == QStringLiteral("--launch-buttons")) {
        ui(controller, mode == QStringLiteral("--launch-buttons"), settings.path());
        return failures ? 1 : 0;
    }
    const QString id = args.value(2);
    for (int i = 1; i < controller.versions().size(); ++i) {
        if (controller.versions().at(i).toMap().value(QStringLiteral("id")).toString() == id)
            controller.selectVersion(i);
    }
    waitVersionSelection(controller);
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
        check(controller.gameCenterConfiguration()->property("status").toInt() == 0,
              QStringLiteral("failed server startup never invokes automatic configuration"));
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
        check(!controller.busy() && controller.startStatus() == 3 && controller.pathStatus() == 3 && clock.elapsed() < 15000 &&
                  !controller.startStatusMessage().contains(QStringLiteral("启动前路径检查未通过")) &&
                  get(QDir(app.applicationDirPath()).filePath(QStringLiteral("logs/server.log"))).contains(
                      QStringLiteral("路径替换提示，继续启动服务端").toUtf8()),
              QStringLiteral("incomplete path replacement continues into normal server startup and unlocks after the invalid fixture executable fails"));
    } else if (mode == QStringLiteral("--controller-lifecycle-child")) {
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
        engine.load(QUrl(QStringLiteral("qrc:/main.qml")));
        if (!check(!engine.rootObjects().isEmpty(), QStringLiteral("load integrated client launch UI"))) return 1;
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        auto *button = findItem(window->contentItem(), QStringLiteral("startClient"));
        if (!check(button && button->isVisible(), QStringLiteral("client launch remains on the game launch page"))) return 1;
        const QDir other(QDir(app.applicationDirPath()).filePath(QStringLiteral("other version")));
        const QString otherServerPath = other.filePath(QStringLiteral("MirServer/GameCenter.exe"));
        const QString otherClientPath = other.filePath(QStringLiteral("客户端/AutoPyProcessFixture.exe"));
        const QString otherRemotePath = other.filePath(QStringLiteral("PSERVER/AutoPyProcessFixture.exe"));
        const QByteArray fixtureBinary = get(app.applicationFilePath());
        for (const QString &path : {otherServerPath, otherClientPath, otherRemotePath}) put(path, fixtureBinary);
        put(other.filePath(QStringLiteral("MirServer/.autopy-shell-probe")), "other version fixture");
        const QString unrelatedToolPath = QDir(controller.gameCenterDir()).filePath(QStringLiteral("AutoPyProcessFixture.exe"));
        put(unrelatedToolPath, fixtureBinary);
        QProcess otherServer, otherClient, otherRemote, unrelatedTool;
        otherServer.start(otherServerPath, QStringList{});
        otherClient.start(otherClientPath, QStringList{});
        otherRemote.start(otherRemotePath, QStringList{});
        unrelatedTool.start(unrelatedToolPath, QStringList{});
        check(otherServer.waitForStarted() && otherClient.waitForStarted() && otherRemote.waitForStarted() && unrelatedTool.waitForStarted(),
              QStringLiteral("prepare other-version processes with identical executable names"));
        const auto cleanupOthers = qScopeGuard([&] {
            for (QProcess *process : {&otherServer, &otherClient, &otherRemote, &unrelatedTool}) {
                if (process->state() != QProcess::NotRunning) { process->kill(); process->waitForFinished(5000); }
            }
        });
        QTest::qWait(150);
        QSignalSpy busyChanges(&controller, &GameController::busyChanged);
        controller.stopGameCenter();
        controller.stopClient();
        QString idleError;
        check(!controller.busy() && busyChanges.isEmpty() && controller.stopStatus() == 0 && controller.clientStopStatus() == 0 &&
                  controller.stopStatusMessage().contains(QStringLiteral("没有可关闭的服务端")) &&
                  controller.clientStopMessage().contains(QStringLiteral("没有可关闭的客户端")) &&
                  ProcessLauncher::runningExecutable(controller.gameCenterExe(), &idleError).isEmpty() && idleError.isEmpty(),
              QStringLiteral("idle close requests return inline messages without invoking shutdown or opening GameCenter"));
        check(unrelatedTool.state() == QProcess::Running,
              QStringLiteral("ordinary tools in the server directory are not treated as running server components"));
        check(otherServer.state() == QProcess::Running && otherClient.state() == QProcess::Running && otherRemote.state() == QProcess::Running &&
                  ProcessLauncher::runningExecutable(controller.remoteLauncher(), &idleError).isEmpty() && idleError.isEmpty(),
              QStringLiteral("other-version server, client and remote processes do not count as closable targets"));
        QSignalSpy started(&controller, &GameController::operationFinished);
        QMetaObject::invokeMethod(button, "clicked");
        if (started.isEmpty()) started.wait(390000);
        check(started.size() == 1 && started.first().first().toBool(),
              QStringLiteral("game-page button starts the existing version client workflow"), controller.versionClientMessage());
        check(controller.versionClientStatus() == 2 && controller.pServerStatus() == 2 && !controller.busy(),
              QStringLiteral("remote and generated client both report successful startup"));
        waitAction(controller, QStringLiteral("startClient"), false);
        check(controller.pServerStatus() == 2 && controller.pServerStatusMessage().contains(QStringLiteral("已经启动")),
              QStringLiteral("repeat client launch reuses remote"));
        // 模拟客户端自行退出，确认不会锁住控制器，且仍可再次启动和正常关闭。
        const QDir generatedClient(controller.versionClientDir());
        put(generatedClient.filePath(QStringLiteral("desktop-stop.flag")), "external close");
        QString externalCloseError;
        QElapsedTimer externalCloseTimer;
        externalCloseTimer.start();
        while (externalCloseTimer.elapsed() < 5000 &&
               !ProcessLauncher::runningClient(generatedClient.absolutePath(), {}, &externalCloseError).isEmpty())
            QTest::qWait(50);
        check(externalCloseError.isEmpty() && !controller.busy() &&
                  ProcessLauncher::runningClient(generatedClient.absolutePath(), {}, &externalCloseError).isEmpty(),
              QStringLiteral("external client exit leaves controller responsive"), externalCloseError);
        QFile::remove(generatedClient.filePath(QStringLiteral("desktop-stop.flag")));
        waitAction(controller, QStringLiteral("startClient"));
        check(controller.versionClientStatus() == 2 && !controller.busy(),
              QStringLiteral("client restarts after external exit"));
        waitAction(controller, QStringLiteral("stopClient"));
        check(controller.clientStopStatus() == 2 && controller.pServerStatus() == 2 && !controller.busy(),
              QStringLiteral("both shutdown outcomes are exposed to QML"));
        controller.stopClient();
        check(!controller.busy() && controller.clientStopStatus() == 0 && controller.clientStopMessage().contains(QStringLiteral("没有可关闭的客户端")),
              QStringLiteral("repeated client close skips shutdown and reports no target"));
        QProcess clientOnly;
        clientOnly.start(QDir(controller.versionClientDir()).filePath(QStringLiteral("AutoPyProcessFixture.exe")), QStringList{});
        check(clientOnly.waitForStarted(), QStringLiteral("prepare client without its remote launcher"));
        QTest::qWait(100);
        waitAction(controller, QStringLiteral("stopClient"));
        clientOnly.waitForFinished(2000);
        check(controller.clientStopStatus() == 2 && controller.pServerStatus() == 0 && clientOnly.state() == QProcess::NotRunning,
              QStringLiteral("client-only shutdown does not run a nonexistent remote shutdown"));
        QProcess remoteOnly;
        remoteOnly.start(controller.remoteLauncher(), QStringList{});
        check(remoteOnly.waitForStarted(), QStringLiteral("prepare remaining remote without a client"));
        QTest::qWait(100);
        waitAction(controller, QStringLiteral("stopClient"));
        remoteOnly.waitForFinished(2000);
        check(controller.clientStopStatus() == 2 && controller.pServerStatus() == 2 && remoteOnly.state() == QProcess::NotRunning &&
                  controller.clientStopMessage().contains(QStringLiteral("没有可关闭的客户端")),
              QStringLiteral("remaining remote is cleaned up while reporting that the client was not running"));
        check(otherServer.state() == QProcess::Running && otherClient.state() == QProcess::Running && otherRemote.state() == QProcess::Running,
              QStringLiteral("shutdown never closes the other version's processes"));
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
        if (args.contains(QStringLiteral("--skip-auto-configuration"))) controller.setAutoConfigureGameCenter(false);
        const bool automaticConfiguration = controller.autoConfigureGameCenter();
        auto *configuration = qobject_cast<GameCenterConfigurator *>(controller.gameCenterConfiguration());
        const QString engineDir = QDir(controller.gameCenterDir()).filePath(QStringLiteral("Mir200"));
        bool configuredBeforeEngine = false;
        QObject::connect(configuration, &GameCenterConfigurator::statusChanged, &controller, [&]() {
            if (configuration->status() == 2 && controller.startStatus() == 1) {
                QString error;
                configuredBeforeEngine = ProcessLauncher::runningClient(engineDir,
                    {QStringLiteral("M2Server.exe")}, &error).isEmpty() && error.isEmpty();
            }
        });
        QSignalSpy configurationFinished(configuration, &GameCenterConfigurator::completed);
        const bool started = waitAction(controller, QStringLiteral("startGameCenter"));
        check(started && controller.startStatus() == 2 && controller.pathStatus() == 1,
              QStringLiteral("real startup completes with matching configuration"));
        if (automaticConfiguration)
            check(started && configuredBeforeEngine && configurationFinished.size() == 1 && configurationFinished.first().first().toBool() &&
                      configuration->status() == 2 && !controller.busy() && controller.startStatus() == 2,
                  QStringLiteral("startup completes real wizard configuration before starting M2"), configuration->statusMessage());
        else
            check(started && configurationFinished.isEmpty() && configuration->status() == 0 && !controller.busy(),
                  QStringLiteral("startup bypasses real wizard configuration when disabled"));
        if (started && configuration->status() == 2 && args.contains(QStringLiteral("--repeat-configuration"))) {
            for (int repeat = 0; repeat < 2; ++repeat) {
                waitAction(controller, QStringLiteral("testGameCenterConfiguration"));
                check(configuration->status() == 2 && !controller.busy() && controller.startStatus() == 2,
                      QStringLiteral("manual repeat completes while preserving the running server"), configuration->statusMessage());
            }
        }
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
