// DeviceCalibration: a read-only view of what the current device's stored calibration contains
// (Device Info > Calibration). mybench reads and applies the calibration memory; there is no
// write path here or anywhere else. The data comes from Device::calibrationInfo(); the QML
// singleton `DeviceCalibration` exposes it as text and a flat table.
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <mydaq/device.h>

QT_BEGIN_NAMESPACE
class QQmlEngine;
class QJSEngine;
QT_END_NAMESPACE

namespace mybench {

class DeviceCalibration : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool simulated READ simulated NOTIFY changed)
    // "2026-11-06" (UTC date), empty when unknown.
    Q_PROPERTY(QString aiAoDate READ aiAoDate NOTIFY changed)
    Q_PROPERTY(QString dmmDate READ dmmDate NOTIFY changed)
    Q_PROPERTY(QString userInfo READ userInfo NOTIFY changed)
    Q_PROPERTY(bool checksumsOk READ checksumsOk NOTIFY changed)
    Q_PROPERTY(bool backupMatches READ backupMatches NOTIFY changed)
    // "Checksums OK, backup copy identical", or what is wrong; "Not available" without data.
    Q_PROPERTY(QString statusText READ statusText NOTIFY changed)
    Q_PROPERTY(bool statusOk READ statusOk NOTIFY changed)
    // [{section, name, formula, gain, offset, gainText, offsetText}], in display order.
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
    // "mybench reads and applies this calibration; it never writes it."
    Q_PROPERTY(QString policyText READ policyText CONSTANT)
    // What the stored calibration holds that the device API does not hand to the app.
    Q_PROPERTY(QStringList missing READ missing CONSTANT)

public:
    static DeviceCalibration* instance();
    static DeviceCalibration* create(QQmlEngine*, QJSEngine*);

    explicit DeviceCalibration(QObject* parent = nullptr);

    bool available() const { return m_info.available; }
    bool simulated() const { return m_info.simulated; }
    QString aiAoDate() const;
    QString dmmDate() const;
    QString userInfo() const { return m_info.userInfo; }
    bool checksumsOk() const { return m_info.checksumsOk; }
    bool backupMatches() const { return m_info.backupMatches; }
    QString statusText() const;
    bool statusOk() const { return m_info.available && m_info.checksumsOk && m_info.backupMatches; }
    QVariantList rows() const { return m_rows; }
    static QString policyText();
    static QStringList missing();

    // Re-reads the calibration of the current device (also done when the device changes).
    Q_INVOKABLE void refresh();
    // The same view for any device (tests).
    void load(const mydaq::CalibrationInfo& info);

signals:
    void changed();

private:
    mydaq::CalibrationInfo m_info;
    QVariantList m_rows;
};

}  // namespace mybench
