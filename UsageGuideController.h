#pragma once

#include "UsageGuideSession.h"

class UsageGuideController : public UsageGuideSession {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)

public:
    explicit UsageGuideController(QObject *parent = nullptr);
    bool enabled() const { return m_enabled; }
    void setEnabled(bool enabled);

    Q_INVOKABLE void beginOnLaunch();

signals:
    void enabledChanged();

private:
    bool saveEnabled(bool enabled);
    bool finish() override;
    bool m_enabled = true;
    bool m_launchChecked = false;
};
