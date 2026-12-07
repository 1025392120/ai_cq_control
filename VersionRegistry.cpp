#include "VersionRegistry.h"
#include "FileOperations.h"

#include <QDir>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

namespace {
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
            if (matches.size() != 1)
                continue;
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
        else
            version.issues << QStringLiteral("补丁目录应包含一个配套登录器：%1").arg(version.patchDir);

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

bool VersionRegistry::reload(QString *error)
{
    QByteArray bytes;
    if (!FileOperations::read(configPath(), &bytes, error))
        return false;
    QJsonParseError parseError;
    const QJsonObject document = QJsonDocument::fromJson(bytes, &parseError).object();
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
    const QJsonArray array = document.value(QStringLiteral("versions")).toArray();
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
        versions.append(version);
    }
    addDiscoveredVersions(collectionDir(), configuredPackages, ids, &versions);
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
            : !version.issues.isEmpty() ? QStringLiteral("（不完整）") : QString();
        result.append(QVariantMap{{QStringLiteral("name"), version.name + state},
                                  {QStringLiteral("id"), version.id},
                                  {QStringLiteral("selectable"), selectable},
                                  {QStringLiteral("details"), version.issues.join(QLatin1Char('\n'))}});
    }
    return result;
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
