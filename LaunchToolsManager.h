#pragma once

#include "ProcessLauncher.h"

#include <QElapsedTimer>
#include <QTimer>
#include <functional>

class LaunchToolsManager : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool itemFilterOpen READ itemFilterOpen NOTIFY filterStateChanged)
    Q_PROPERTY(bool monsterFilterOpen READ monsterFilterOpen NOTIFY filterStateChanged)
    Q_PROPERTY(int status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString message READ message NOTIFY statusChanged)

public:
    explicit LaunchToolsManager(const QString &appDir, QObject *parent = nullptr);
    ~LaunchToolsManager() override;
    bool busy() const { return m_gmBusy || m_operation != Operation::None; }
    bool itemFilterOpen() const { return m_item.opened; }
    bool monsterFilterOpen() const { return m_monster.opened; }
    bool hasOpenFilters() const { return m_item.processHandle || m_monster.processHandle; }
    int status() const { return m_status; }
    QString message() const { return m_message; }
    Q_INVOKABLE void startGmAssistant();
    void toggleItemFilter(const QString &versionRoot);
    void toggleMonsterFilter(const QString &versionRoot);
    void closeFilters(std::function<void(const OperationResult &)> done);

signals:
    void busyChanged();
    void filterStateChanged();
    void statusChanged();
    void noticeRequested(const QString &title, const QString &message);

private:
    struct Editor {
        quintptr processHandle = 0;
        quintptr window = 0;
        qint64 processId = 0;
        QString path;
        bool opened = false;
    };
    enum class Operation { None, OpenItem, OpenMonster, CloseItem, CloseMonster, CloseAll };
    void toggle(Editor &editor, const QString &versionRoot, const QString &name, Operation opening, Operation closing);
    bool requestClose(Editor &editor, QString *error);
    void pollEditors();
    void finish(const OperationResult &result);
    void updateStatus(int status, const QString &message);
    static void release(Editor &editor);
    QString m_appDir;
    ProcessLauncher m_launcher;
    Editor m_item;
    Editor m_monster;
    QTimer m_timer;
    QElapsedTimer m_clock;
    Operation m_operation = Operation::None;
    std::function<void(const OperationResult &)> m_completion;
    bool m_gmBusy = false;
    int m_status = 0;
    QString m_message;
};
