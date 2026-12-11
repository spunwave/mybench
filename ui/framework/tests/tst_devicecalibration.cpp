// DeviceCalibration: the read-only calibration view of Device Info, on the simulator's made-up block and on
// hand-made CalibrationInfo values. There is no write path to test: the type has none.
#include <mybench/devicecalibration.h>
#include <mybench/devicehub.h>

#include <mydaq/device_manager.h>

#include <QSignalSpy>
#include <QTest>

using namespace Qt::StringLiterals;
using mybench::DeviceCalibration;

class TestDeviceCalibration : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        mybench::DeviceHub::instance()->select(u"sim:0"_s);
        QTRY_VERIFY(mybench::DeviceHub::instance()->isConnected());
    }

    void simulatorBlock()
    {
        DeviceCalibration* cal = DeviceCalibration::instance();
        cal->refresh();
        QVERIFY(cal->available());
        QVERIFY(cal->simulated());
        QVERIFY(cal->statusOk());
        QCOMPARE(cal->aiAoDate(), u"2026-01-01"_s);
        QCOMPARE(cal->dmmDate(), u"2026-01-01"_s);
        QVERIFY(cal->statusText().contains(u"OK"_s));
        QVERIFY(cal->statusText().contains(u"identical"_s));
        QStringList names;
        for (const QVariant& row : cal->rows())
            names << row.toMap().value(u"name"_s).toString();
        for (const QString& wanted : {u"AI ±10 V"_s, u"AI ±2 V"_s, u"AO0 ±10 V"_s, u"AO1 ±2 V"_s, u"DC V 2 V"_s, u"AC A 1 A"_s,
                                      u"Ω 20 MΩ"_s})
            QVERIFY2(names.contains(wanted), qPrintable(wanted));
        QCOMPARE(names.size(), 2 + 4 + 19);
        const QVariantMap first = cal->rows().first().toMap();
        QCOMPARE(first.value(u"section"_s).toString(), u"Analog input"_s);
        QVERIFY(!first.value(u"gainText"_s).toString().isEmpty());
        QVERIFY(first.value(u"formula"_s).toString().contains(u"gain"_s));
    }

    void policyAndMissing()
    {
        QVERIFY(DeviceCalibration::policyText().contains(u"never writes"_s));
        QVERIFY(!DeviceCalibration::missing().isEmpty());
    }

    void damagedMemoryIsShown()
    {
        DeviceCalibration cal;
        mydaq::CalibrationInfo info;
        info.available = true;
        info.checksumsOk = false;
        info.backupMatches = false;
        info.aiAoTime = 1762387200;   // 2025-11-06
        cal.load(info);
        QVERIFY(cal.available());
        QVERIFY(!cal.statusOk());
        QVERIFY(cal.statusText().contains(u"WRONG"_s));
        QVERIFY(cal.statusText().contains(u"DIFFERENT"_s));
        QCOMPARE(cal.aiAoDate(), u"2025-11-06"_s);
        QCOMPARE(cal.dmmDate(), QString());
    }

    void noCalibration()
    {
        DeviceCalibration cal;
        QSignalSpy spy(&cal, &DeviceCalibration::changed);
        cal.load({});
        QVERIFY(!cal.available());
        QCOMPARE(cal.statusText(), u"Not available"_s);
        QVERIFY(cal.rows().isEmpty());
        QCOMPARE(spy.count(), 1);
    }
};

QTEST_MAIN(TestDeviceCalibration)
#include "tst_devicecalibration.moc"
