#include "UsageGuideSession.h"

namespace {
struct GuideStep {
    const char *title;
    const char *instructions;
    const char *controlText;
    const char *result;
};

const GuideStep steps[] = {
    {"选择版本", "1. 在主界面上方找到版本下拉框。\n2. 点击下拉框，展开版本列表。\n3. 点击需要的版本，等待解压和路径配置结束，再继续操作。",
     "请选择版本", "示例版本已选中，版本准备完成"},
    {"启动服务端", "1. 在导航栏进入“启动游戏”。\n2. 点击“启动服务端”。\n3. 等待按钮旁提示启动成功，M2 初始化完成后再启动客户端。",
     "启动服务端", "服务端启动成功，M2 已初始化"},
    {"关闭服务端", "1. 在“启动游戏”页面找到“关闭服务端”。\n2. 点击按钮，等待服务端组件依次退出。\n3. 按钮旁显示关闭成功后，GameCenter 也会退出。",
     "关闭服务端", "服务端已关闭，GameCenter 已退出"},
    {"启动客户端", "1. 确认已选择版本，且服务端已启动成功。\n2. 在“启动游戏”页面点击“启动客户端”。\n3. 等待登录器打开，再在登录器中点击“开始游戏”。",
     "启动客户端", "客户端启动成功，登录器已打开"},
    {"关闭客户端", "1. 在“启动游戏”页面找到“关闭客户端”。\n2. 点击按钮，关闭当前版本的客户端和绑定的远程登录器。\n3. 查看按钮旁的关闭结果。",
     "关闭客户端", "客户端和远程登录器已关闭"}
};
}

UsageGuideSession::UsageGuideSession(QObject *parent) : QObject(parent) {}

QString UsageGuideSession::title() const { return tr(steps[m_stepIndex].title); }
QString UsageGuideSession::instructions() const { return tr(steps[m_stepIndex].instructions); }
QString UsageGuideSession::controlText() const { return tr(steps[m_stepIndex].controlText); }
QString UsageGuideSession::demoResult() const { return tr(steps[m_stepIndex].result); }

void UsageGuideSession::begin()
{
    if (m_active) return;
    m_stepIndex = 0;
    m_active = true;
    emit stepChanged();
    emit activeChanged();
}

void UsageGuideSession::next()
{
    if (!m_active) return;
    if (m_stepIndex < stepCount() - 1) {
        ++m_stepIndex;
        emit stepChanged();
    } else if (finish()) {
        m_active = false;
        emit activeChanged();
    }
}

void UsageGuideSession::previous()
{
    if (m_active && m_stepIndex > 0) {
        --m_stepIndex;
        emit stepChanged();
    }
}

void UsageGuideSession::defer()
{
    if (m_active) {
        m_active = false;
        emit activeChanged();
    }
}
