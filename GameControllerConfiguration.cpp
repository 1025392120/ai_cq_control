#include "gamecontroller.h"
#include "OperationLogger.h"

#include <QSettings>

QVariantList GameController::navigationPages() const
{
    // 页面编号固定，导航显示顺序变化时仍对应原来的功能页面。
    return {
        QVariantMap{{"id", "game"}, {"name", tr("启动游戏")}, {"pageIndex", 0}},
        QVariantMap{{"id", "environment"}, {"name", tr("环境安装")}, {"pageIndex", 1}},
        QVariantMap{{"id", "patch"}, {"name", tr("客户端补丁")}, {"pageIndex", 2}},
        QVariantMap{{"id", "paths"}, {"name", tr("路径替换功能")}, {"pageIndex", 3}},
        QVariantMap{{"id", "dummy"}, {"name", tr("假人配置")}, {"pageIndex", 4}}
    };
}

void GameController::loadNavigationSettings()
{
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("AutoPy"), QStringLiteral("GameCenterControl"));
    const QStringList saved = settings.value(QStringLiteral("navigation/visiblePages"), m_visibleNavigationPages).toStringList();
    m_visibleNavigationPages.clear();
    for (const QVariant &page : navigationPages()) {
        const QString id = page.toMap().value(QStringLiteral("id")).toString();
        if (saved.contains(id))
            m_visibleNavigationPages.append(id);
    }
}

void GameController::setNavigationPageVisible(const QString &id, bool visible)
{
    QStringList updated;
    bool known = false;
    for (const QVariant &page : navigationPages()) {
        const QString pageId = page.toMap().value(QStringLiteral("id")).toString();
        known = known || pageId == id;
        if (pageId == id ? visible : m_visibleNavigationPages.contains(pageId))
            updated.append(pageId);
    }
    if (!known || updated == m_visibleNavigationPages)
        return;

    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("AutoPy"), QStringLiteral("GameCenterControl"));
    settings.setValue(QStringLiteral("navigation/visiblePages"), updated);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        // 保存失败时保留原设置，通知界面恢复勾选状态。
        settings.setValue(QStringLiteral("navigation/visiblePages"), m_visibleNavigationPages);
        emit visibleNavigationPagesChanged();
        emit operationFinished(false, tr("保存设置"), tr("无法保存导航显示设置，请检查设置目录的写入权限。"));
        return;
    }
    m_visibleNavigationPages = updated;
    emit visibleNavigationPagesChanged();
}

void GameController::setAutoConfigureGameCenter(bool enabled)
{
    if (m_autoConfigureGameCenter == enabled)
        return;
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("AutoPy"), QStringLiteral("GameCenterControl"));
    settings.setValue(QStringLiteral("startup/autoConfigureGameCenter"), enabled);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        // 保存失败时保留内存中的原设置，并通知勾选框恢复显示。
        settings.setValue(QStringLiteral("startup/autoConfigureGameCenter"), m_autoConfigureGameCenter);
        emit autoConfigureGameCenterChanged();
        emit operationFinished(false, QStringLiteral("保存设置"), QStringLiteral("无法保存自动配置设置，请检查设置目录的写入权限。"));
        return;
    }
    m_autoConfigureGameCenter = enabled;
    emit autoConfigureGameCenterChanged();
}

void GameController::beginConfiguredStartup(const QString &exe, const QString &name)
{
    if (!m_configureBeforeStartup) {
        startGameCenterEngine(exe, name);
        return;
    }
    launchUpdate(m_serverStart, 1, QStringLiteral("正在打开 GameCenter，尚未启动游戏服务器…"));
    m_server.openController(exe, [this, exe, name](const OperationResult &result, qint64 controllerPid) {
        if (!result.success) {
            finishLaunch(m_serverStart, QStringLiteral("server"), QStringLiteral("启动服务端"), name, result);
            return;
        }
        OperationLogger(m_appDir, QStringLiteral("server"), name).write(QStringLiteral("控制台就绪"), result.message);
        m_preparedServerExe = exe;
        m_preparedVersionName = name;
        m_preparedControllerPid = controllerPid;
        m_waitingForStartupConfiguration = true;
        launchUpdate(m_serverStart, 1, QStringLiteral("正在执行启动前自动配置，完成后启动游戏服务器…"));
        m_gameCenterConfiguration.configure(exe, name, controllerPid);
    });
}

void GameController::finishGameCenterConfiguration(bool success, const QString &message)
{
    if (!m_waitingForStartupConfiguration) {
        emit operationFinished(success, QStringLiteral("GameCenter 自动配置"), message);
        return;
    }
    m_waitingForStartupConfiguration = false;
    const QString exe = m_preparedServerExe;
    const QString name = m_preparedVersionName;
    const qint64 controllerPid = m_preparedControllerPid;
    m_preparedServerExe.clear();
    m_preparedVersionName.clear();
    m_preparedControllerPid = 0;
    if (!success) {
        finishLaunch(m_serverStart, QStringLiteral("server"), QStringLiteral("启动服务端"), name,
                     {false, QStringLiteral("自动配置未完成，本次不执行游戏服务器启动流程。\n") + message});
        return;
    }
    startGameCenterEngine(exe, name, controllerPid);
}

void GameController::startGameCenterEngine(const QString &exe, const QString &name, qint64 controllerPid)
{
    launchUpdate(m_serverStart, 1, QStringLiteral("正在启动游戏服务器并等待 M2 初始化…"));
    const auto done = [this, name](const OperationResult &result) {
        if (result.success)
            launchUpdate(m_serverStop, 0, QStringLiteral("等待关闭"));
        finishLaunch(m_serverStart, QStringLiteral("server"), QStringLiteral("启动服务端"), name, result);
    };
    if (controllerPid > 0)
        m_server.startPrepared(exe, controllerPid, done);
    else
        m_server.run(exe, true, done);
}

void GameController::testGameCenterConfiguration()
{
    if (busy())
        return;
    const auto *selected = requireVersion(QStringLiteral("gamecenter_configuration"),
                                          QStringLiteral("测试自动配置"));
    if (selected)
        m_gameCenterConfiguration.configure(selected->serverExe, selected->name);
}
