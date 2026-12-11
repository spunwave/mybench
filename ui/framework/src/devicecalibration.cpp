#include "mybench/devicecalibration.h"

#include "mybench/devicehub.h"

#include <QDateTime>
#include <QJSEngine>
#include <QTimeZone>
#include <QVariantMap>

using namespace Qt::StringLiterals;

namespace mybench {

namespace {

QString dateText(qint64 seconds)
{
    return seconds > 0 ? QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::UTC).date().toString(Qt::ISODate) : QString();
}

QString constantText(double value)
{
    return QString::number(value, 'g', 9);
}

}  // namespace

DeviceCalibration::DeviceCalibration(QObject* parent) : QObject(parent)
{
    connect(DeviceHub::instance(), &DeviceHub::currentChanged, this, &DeviceCalibration::refresh);
    connect(DeviceHub::instance(), &DeviceHub::connectionChanged, this, &DeviceCalibration::refresh);
    refresh();
}

DeviceCalibration* DeviceCalibration::instance()
{
    static DeviceCalibration* const calibration = new DeviceCalibration;
    return calibration;
}

DeviceCalibration* DeviceCalibration::create(QQmlEngine*, QJSEngine*)
{
    DeviceCalibration* calibration = instance();
    QJSEngine::setObjectOwnership(calibration, QJSEngine::CppOwnership);
    return calibration;
}

void DeviceCalibration::refresh()
{
    mydaq::CalibrationInfo info;
    if (const mydaq::DevicePtr device = DeviceHub::instance()->device()) {
        try {
            info = device->calibrationInfo();
        } catch (const std::exception&) {
            info = {};
        }
    }
    load(info);
}

void DeviceCalibration::load(const mydaq::CalibrationInfo& info)
{
    m_info = info;
    m_rows.clear();
    for (const mydaq::CalibrationEntry& entry : info.entries)
        m_rows.append(QVariantMap{{u"section"_s, entry.section}, {u"name"_s, entry.name}, {u"formula"_s, entry.formula},
                                  {u"gain"_s, entry.gain}, {u"offset"_s, entry.offset},
                                  {u"gainText"_s, constantText(entry.gain)}, {u"offsetText"_s, constantText(entry.offset)}});
    emit changed();
}

QString DeviceCalibration::aiAoDate() const
{
    return dateText(m_info.aiAoTime);
}

QString DeviceCalibration::dmmDate() const
{
    return dateText(m_info.dmmTime);
}

QString DeviceCalibration::statusText() const
{
    if (!m_info.available)
        return tr("Not available");
    return tr("Checksums %1, backup copy %2")
        .arg(m_info.checksumsOk ? tr("OK") : tr("WRONG"), m_info.backupMatches ? tr("identical") : tr("DIFFERENT"));
}

QString DeviceCalibration::policyText()
{
    return tr("mybench reads and applies this calibration; it never writes it.");
}

QStringList DeviceCalibration::missing()
{
    return {
        tr("Temperature word of each section header"),
        tr("AI ranges other than ±10 V and ±2 V (the myDAQ does not use them)"),
        tr("Audio output blocks (nominal)"),
        tr("Calibration due date and uncertainty (not stored in the memory)"),
    };
}

}  // namespace mybench
