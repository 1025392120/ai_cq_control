#pragma once

#include <QStringList>
#include <QVariantList>
#include <QVector>
#include <functional>
#include <utility>

struct VersionInfo {
    static const QStringList &defaultPathFiles();
    QString id;
    QString name;
    QString package;
    QString serverDir;
    QString serverExe;
    QString patchDir;
    QString remoteLauncher;
    QString clientExe;
    QStringList legacyServerRoots;
    QStringList issues;
    QStringList archives;
    QStringList pathReplacementFiles = defaultPathFiles();
    QString pathConfigurationMessage;
    bool pathConfigurationGenerated = false;
    bool awaitingExtraction = false;
    bool enabled = true;
};

class VersionRegistry {
public:
    using Progress = std::function<void(const QString &, const QString &, int, qint64, qint64)>;
    explicit VersionRegistry(const QString &appDir);
    QString collectionDir() const;
    QString clientDir() const;
    QString configPath() const;
    bool reload(QString *error, bool createPathConfigurations = true);
    void refreshPathConfiguration(const QString &id);
    bool extractVersion(const QString &id, QString *error);
    bool reextractVersion(const QString &id, QString *error);
    void setProgressCallback(Progress progress) { m_progress = std::move(progress); }
    bool clientNeedsPreparation() const;
    bool prepareClient(QString *error) const;
    QVariantList choices() const;
    const VersionInfo *find(const QString &id) const;
    static QString pathConfigurationFileName();
    static void loadPathConfiguration(VersionInfo *version, bool createMissing);

private:
    QString m_appDir;
    QVector<VersionInfo> m_versions;
    Progress m_progress;
};
