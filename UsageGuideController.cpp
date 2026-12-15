#include "UsageGuideController.h"

#include <QSettings>

UsageGuideController::UsageGuideController(QObject *parent) : UsageGuideSession(parent)
{
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("AutoPy"), QStringLiteral("GameCenterControl"));
    m_enabled = settings.value(QStringLiteral("startup/usageGuideEnabled"), true).toBool();
}

bool UsageGuideController::saveEnabled(bool enabled)
{
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("AutoPy"), QStringLiteral("GameCenterControl"));
    settings.setValue(QStringLiteral("startup/usageGuideEnabled"), enabled);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        m_errorMessage = tr("无法保存使用引导设置，请检查设置目录的写入权限。\n设置文件：%1").arg(settings.fileName());
        emit errorChanged();
        emit enabledChanged();
        return false;
    }
    m_errorMessage.clear();
    emit errorChanged();
    m_enabled = enabled;
    emit enabledChanged();
    return true;
}

void UsageGuideController::setEnabled(bool enabled)
{
    if (m_enabled != enabled)
        saveEnabled(enabled);
}

void UsageGuideController::beginOnLaunch()
{
    // 每个主窗口生命周期只检查一次，设置中重新开启只影响下次启动。
    if (m_launchChecked)
        return;
    m_launchChecked = true;
    if (!m_enabled)
        return;
    begin();
}

bool UsageGuideController::finish()
{
    // 只有首次引导完成才修改持久化开关，手动演示使用独立的会话。
    return saveEnabled(false);
}
