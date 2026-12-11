#include "mybench/remotesettings.h"

#include <QJSEngine>
#include <QSettings>

using namespace Qt::StringLiterals;

namespace mybench {

namespace {
const QString kKey = u"remote/mcp"_s;
}

RemoteSettings::RemoteSettings(QObject* parent) : QObject(parent)
{
    m_mode = normalized(QSettings().value(kKey, u"off"_s).toString());
    if (m_mode != u"off")
        m_lastOn = m_mode;
}

RemoteSettings* RemoteSettings::instance()
{
    static RemoteSettings* const settings = new RemoteSettings;
    return settings;
}

RemoteSettings* RemoteSettings::create(QQmlEngine*, QJSEngine*)
{
    RemoteSettings* settings = instance();
    QJSEngine::setObjectOwnership(settings, QJSEngine::CppOwnership);
    return settings;
}

QString RemoteSettings::normalized(const QString& mode)
{
    const QString m = mode.trimmed().toLower();
    return m == u"observe" || m == u"control" ? m : u"off"_s;
}

void RemoteSettings::assign(const QString& mode, bool persist)
{
    const QString value = normalized(mode);
    if (value != u"off")
        m_lastOn = value;
    if (persist)
        QSettings().setValue(kKey, value);
    if (value == m_mode)
        return;
    m_mode = value;
    emit modeChanged();
}

void RemoteSettings::setMode(const QString& mode) { assign(mode, true); }

void RemoteSettings::applyStartup(const QString& mode) { assign(mode, false); }

void RemoteSettings::setEnabled(bool enabled) { assign(enabled ? m_lastOn : u"off"_s, true); }

void RemoteSettings::setCanControl(bool control)
{
    if (enabled())
        assign(control ? u"control"_s : u"observe"_s, true);
    else
        m_lastOn = control ? u"control"_s : u"observe"_s;   // the level the next "on" starts with
}

void RemoteSettings::setAvailable(bool available)
{
    if (available == m_available)
        return;
    m_available = available;
    emit availableChanged();
}

void RemoteSettings::setStatus(const QString& status)
{
    if (status == m_status)
        return;
    m_status = status;
    emit statusChanged();
}

}  // namespace mybench
