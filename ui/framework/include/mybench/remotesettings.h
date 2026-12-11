// RemoteSettings: the Preferences switch of the remote control (MCP, docs/mcp.md). The framework
// only holds the setting; the MCP server (integrations/mcp, linked into the app) listens to
// modeChanged and starts or stops its local socket, and reports what it did in status.
//
//     RemoteSettings.available   an MCP server is built into this app (false in builds without it)
//     RemoteSettings.mode        "off" (default) | "observe" (read only) | "control" (can change settings)
//     RemoteSettings.status      "" when off; "Listening" or why it cannot listen
//
// The mode is persisted as the setting remote/mcp. A command-line --mcp[=...] decides the mode of
// that run only (applyStartup) without overwriting the setting.
#pragma once

#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>

QT_BEGIN_NAMESPACE
class QQmlEngine;
class QJSEngine;
QT_END_NAMESPACE

namespace mybench {

class RemoteSettings : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(QString mode READ mode WRITE setMode NOTIFY modeChanged)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY modeChanged)           // mode is not "off"
    Q_PROPERTY(bool canControl READ canControl WRITE setCanControl NOTIFY modeChanged)  // mode is "control"
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)

public:
    static RemoteSettings* instance();
    static RemoteSettings* create(QQmlEngine*, QJSEngine*);

    bool available() const { return m_available; }
    QString mode() const { return m_mode; }
    bool enabled() const { return m_mode != u"off"; }
    bool canControl() const { return m_mode == u"control"; }
    QString status() const { return m_status; }

    // "off", "observe" or "control" (anything else, empty, or "0"/"false" -> off; "1"/"true"/"" with
    // a flag is the caller's business). Persists the setting.
    void setMode(const QString& mode);
    void setEnabled(bool enabled);      // on keeps the access level asked for before ("observe" at first)
    void setCanControl(bool control);   // observe <-> control while enabled

    // The mode of this run when the command line gave one: not persisted.
    void applyStartup(const QString& mode);

    // For the host (the MCP server of the app).
    void setAvailable(bool available);
    void setStatus(const QString& status);

    static QString normalized(const QString& mode);

signals:
    void availableChanged();
    void modeChanged();
    void statusChanged();

private:
    explicit RemoteSettings(QObject* parent = nullptr);
    void assign(const QString& mode, bool persist);

    bool m_available = false;
    QString m_mode = QStringLiteral("off");
    QString m_lastOn = QStringLiteral("observe");
    QString m_status;
};

}  // namespace mybench
