#pragma once

#include <QObject>
#include <QString>

// 独立会话只维护步骤，不持有版本选择和服务端、客户端业务接口。
class UsageGuideSession : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(int stepIndex READ stepIndex NOTIFY stepChanged)
    Q_PROPERTY(int stepCount READ stepCount CONSTANT)
    Q_PROPERTY(QString title READ title NOTIFY stepChanged)
    Q_PROPERTY(QString instructions READ instructions NOTIFY stepChanged)
    Q_PROPERTY(QString controlText READ controlText NOTIFY stepChanged)
    Q_PROPERTY(QString demoResult READ demoResult NOTIFY stepChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorChanged)

public:
    explicit UsageGuideSession(QObject *parent = nullptr);
    bool active() const { return m_active; }
    int stepIndex() const { return m_stepIndex; }
    int stepCount() const { return 5; }
    QString title() const;
    QString instructions() const;
    QString controlText() const;
    QString demoResult() const;
    QString errorMessage() const { return m_errorMessage; }
    Q_INVOKABLE void begin();
    Q_INVOKABLE void next();
    Q_INVOKABLE void previous();
    Q_INVOKABLE void defer();

signals:
    void activeChanged();
    void stepChanged();
    void errorChanged();

protected:
    virtual bool finish() { return true; }
    QString m_errorMessage;

private:
    bool m_active = false;
    int m_stepIndex = 0;
};
