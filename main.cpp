#include "VersionPackageCleaner.h"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QUrl>
#include <cstring>

#include "gamecontroller.h"

#ifdef Q_OS_WIN
#include <shobjidl.h>
#endif

int main(int argc, char **argv) {
    if (argc > 1 && std::strcmp(argv[1], "--cleanup-version-package") == 0) {
        // 管理员清理子进程复用相同删除实现，不创建主窗口或启动任何游戏进程。
        QCoreApplication helper(argc, argv);
        return VersionPackageCleaner::runHelper(helper.arguments());
    }
#ifdef Q_OS_WIN
    // 使用独立的任务栏标识，确保从 IDE 启动和最小化时仍显示 AutoPy 图标。
    SetCurrentProcessExplicitAppUserModelID(L"AutoPy.GameCenterControl");
#endif
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#ifdef Q_OS_WIN
    // 避免游戏切换显示模式后桌面 OpenGL 驱动阻塞交换缓冲，保留 QML 的着色器和粒子效果。
    QCoreApplication::setAttribute(Qt::AA_UseOpenGLES);
#endif
#endif
    QGuiApplication app(argc, argv);
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/autopy.png")));
    GameController controller;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("gameController"), &controller);
    const QUrl url(QStringLiteral("qrc:/main.qml"));
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreated, &app,
                     [url](QObject *object, const QUrl &objectUrl) {
        if (!object && objectUrl == url) QCoreApplication::exit(-1);
    }, Qt::QueuedConnection);
    engine.load(url);
    return app.exec();
}
