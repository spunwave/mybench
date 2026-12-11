// Data Logger panel layout (offscreen): chart left, control column right, value
// cards at the bottom, at wide, split and narrow sizes; the Log File tool's single Format choice
// shows a restored ELVISmx layout.
#include "logcontroller.h"
#include "panellayoutcheck.h"

#include <mybench/devicehub.h>
#include <mybench/offscreen.h>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace Qt::StringLiterals;
using mybench::instruments::LogController;

// Items by objectName through the visual tree (Repeater delegates have no QObject parent).
static QQuickItem* findItem(QQuickItem* item, const QString& name)
{
    if (!item)
        return nullptr;
    if (item->objectName() == name)
        return item;
    for (QQuickItem* child : item->childItems())
        if (QQuickItem* found = findItem(child, name))
            return found;
    return nullptr;
}

class TestLogQml : public QObject
{
    Q_OBJECT


    // Every object with a display title (the InstrumentPanel and its pane parts) shows none:
    // the values are in their controls ("less text, more instrument").
    static void verifyNoDisplayText(QObject* root)
    {
        int panels = 0;
        for (QObject* o : root->findChildren<QObject*>()) {
            if (o->metaObject()->indexOfProperty("displayTitle") < 0)
                continue;
            ++panels;
            QCOMPARE(o->property("displayTitle").toString(), QString());
            if (o->metaObject()->indexOfProperty("displayInfo") >= 0)
                QVERIFY(o->property("displayInfo").toString().trimmed().size() <= 40);   // a short fragment, not a sentence
        }
        QVERIFY(panels > 0);
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        mybench::InstrumentController::setRestoreSavedSettings(false);
    }

    // The seven target windows (LAYOUT.md section 2). The logger's display may be below 200 px in
    // the smallest panes only because of the shared header / dock: checked at 90 % of the table.
    void targetWindows_data()
    {
        QTest::addColumn<int>("index");
        const auto panes = mybench::testing::targetPanes();
        for (int i = 0; i < panes.size(); ++i)
            QTest::newRow(qPrintable(panes.at(i).tag)) << i;
    }
    void targetWindows()
    {
        QFETCH(int, index);
        const mybench::testing::TargetPane target = mybench::testing::targetPanes().at(index);
        LogController log;
        log.initialize();
        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(MYBENCH_QML_DIR));
        mybench::OffscreenWindow offscreen(target.pane);
        if (!offscreen.isValid())
            QSKIP("no graphics device");
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nimport MyBench.Instruments.Log\nLogPanel { }\n", QUrl());
        std::unique_ptr<QObject> root(component.beginCreate(engine.rootContext()));
        QVERIFY2(root, qPrintable(component.errorString()));
        root->setProperty("controller", QVariant::fromValue(&log));
        component.completeCreate();
        auto* item = qobject_cast<QQuickItem*>(root.get());
        offscreen.setRootItem(item);
        offscreen.renderFrame();
        offscreen.renderFrame();
        const QString error = mybench::testing::checkPane(item, target);
        QVERIFY2(error.isEmpty(), qPrintable(target.tag + u": "_s + error));
        if (auto* shown = mybench::testing::findInstrumentPanel(item)->property("displayArea").value<QQuickItem*>())
            qInfo().noquote() << "display" << target.tag << shown->width() << "x" << shown->height();
        offscreen.setRootItem(nullptr);
    }

    // Free-flow: above 1 kS/s the panel shows what the setup costs, refuses what cannot run, offers
    // the Capture format, and marks lost samples in the chart.
    void freeFlowCard()
    {
        LogController log;
        log.initialize();
        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(MYBENCH_QML_DIR));
        mybench::OffscreenWindow offscreen(QSize(1440, 900));
        if (!offscreen.isValid())
            QSKIP("no graphics device");
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nimport MyBench.Instruments.Log\nLogPanel { }\n", QUrl());
        std::unique_ptr<QObject> root(component.beginCreate(engine.rootContext()));
        QVERIFY2(root, qPrintable(component.errorString()));
        root->setProperty("controller", QVariant::fromValue(&log));
        component.completeCreate();
        auto* item = qobject_cast<QQuickItem*>(root.get());
        offscreen.setRootItem(item);
        offscreen.renderFrame();
        auto* card = findItem(item, u"logFreeFlow"_s);
        QVERIFY(card);
        QVERIFY(!card->isVisible());   // a slow log has no use for it
        // Rate knob reaches the device's limit.
        auto* knob = findItem(item, u"logRateKnob"_s);
        QVERIFY(knob);
        QCOMPARE(knob->property("values").toList().last().toInt(), 200000);

        log.setSamplingRate(200000);
        log.setAi1Enabled(true);
        offscreen.renderFrame();
        QVERIFY(card->isVisible());
        QVERIFY(findItem(item, u"logBudget"_s)->property("text").toString().contains(u"2 × 200 kS/s"_s));
        // A text file (the default format) cannot follow that: the card says so and how to go on.
        auto* problem = findItem(item, u"logProblem"_s);
        QVERIFY(problem->isVisible());
        QVERIFY(problem->property("text").toString().contains(u"Capture format"_s));
        root->setProperty("tool", u"file"_s);
        offscreen.renderFrame();
        auto* fileType = root->findChild<QQuickItem*>(u"logFileType"_s);
        QCOMPARE(fileType->property("model").toList().size(), 4);
        log.setFileType(LogController::CaptureFile);
        offscreen.renderFrame();
        QCOMPARE(fileType->property("currentIndex").toInt(), int(LogController::CaptureFile));
        QVERIFY(!problem->isVisible());
        QVERIFY(findItem(item, u"logOpenCapture"_s)->isVisible());

        // A lost stretch is marked in the chart and counted on the card.
        log.setBufferSeconds(0.2);
        log.setSamplingRate(5000);
        log.setStopAfterEnabled(false);
        log.run();
        QTRY_VERIFY_WITH_TIMEOUT(log.state() == mybench::InstrumentController::Running, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(log.ai0()->count() > 2000, 5000);
        QCOMPARE(findItem(item, u"logGapSummary"_s)->property("text").toString(), u"No samples lost"_s);
        log.stallWorker(1.5);
        QTRY_VERIFY_WITH_TIMEOUT(log.gapCount() >= 1, 8000);
        offscreen.renderFrame();
        auto* marks = root->findChild<QObject*>(u"logGapMarks"_s);
        QVERIFY(marks);
        QCOMPARE(marks->property("count").toInt(), log.gapCount());
        QVERIFY(findItem(item, u"logGapSummary"_s)->property("text").toString().contains(u"1 gap"_s));
        // Review aid: MYBENCH_TEST_SHOT_DIR=<dir> saves the states in both color schemes.
        const QString shotDir = qEnvironmentVariable("MYBENCH_TEST_SHOT_DIR");
        auto shot = [&](const QString& name) {
            if (shotDir.isEmpty())
                return;
            for (auto scheme : {Qt::ColorScheme::Dark, Qt::ColorScheme::Light}) {
                QGuiApplication::styleHints()->setColorScheme(scheme);
                for (int i = 0; i < 4; ++i) {
                    QTest::qWait(60);
                    offscreen.renderFrame();
                }
                offscreen.grab().save(u"%1/freeflow-%2-%3.png"_s.arg(shotDir, name,
                                      scheme == Qt::ColorScheme::Dark ? u"dark"_s : u"light"_s));
            }
        };
        root->setProperty("tool", QString());
        QMetaObject::invokeMethod(root.get(), "showSpan", Q_ARG(int, 4));
        shot(u"gap"_s);
        log.stop();
        QTRY_VERIFY_WITH_TIMEOUT(log.state() == mybench::InstrumentController::Idle, 5000);
        if (!shotDir.isEmpty()) {
            // Running at the device's limit, a 100 ms window.
            log.setBufferSeconds(10);
            log.setSamplingRate(200000);
            log.run();
            QTRY_VERIFY_WITH_TIMEOUT(log.ai0()->count() > 600000, 10000);
            QMetaObject::invokeMethod(root.get(), "showSpan", Q_ARG(int, 1));
            shot(u"running"_s);
            log.stop();
            QTRY_VERIFY_WITH_TIMEOUT(log.state() == mybench::InstrumentController::Idle, 5000);
            // A 10 s capture of both channels, opened again to scroll and convert.
            QTemporaryDir dir;
            log.setFolder(dir.path());
            log.setStopAfterEnabled(true);
            log.setStopAfterMinutes(10.0 / 60.0);
            log.startRecording();
            QTRY_VERIFY_WITH_TIMEOUT(log.state() == mybench::InstrumentController::Idle, 20000);
            const QString file = log.recordFile();
            QVERIFY(log.openRecording(QUrl::fromLocalFile(file), 0).isEmpty());
            root->setProperty("tool", u"file"_s);
            QMetaObject::invokeMethod(root.get(), "showSpan", Q_ARG(int, 3));
            shot(u"opened"_s);
        }
        offscreen.setRootItem(nullptr);
    }

    void layoutAtSizes_data()
    {
        QTest::addColumn<QSize>("size");
        QTest::newRow("1440") << QSize(1440, 900);
        QTest::newRow("split") << QSize(640, 700);
        QTest::newRow("narrow") << QSize(420, 620);
    }

    void layoutAtSizes()
    {
        QFETCH(QSize, size);
        LogController log;
        log.initialize();
        log.setFileLayout(LogController::ElvismxLayout);     // as restored from an old session
        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(MYBENCH_QML_DIR));
        mybench::OffscreenWindow offscreen(size);
        if (!offscreen.isValid())
            QSKIP("no graphics device");
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nimport MyBench.Instruments.Log\nLogPanel { }\n", QUrl());
        std::unique_ptr<QObject> root(component.beginCreate(engine.rootContext()));
        QVERIFY2(root, qPrintable(component.errorString()));
        root->setProperty("controller", QVariant::fromValue(&log));
        component.completeCreate();
        auto* item = qobject_cast<QQuickItem*>(root.get());
        QVERIFY(item);
        offscreen.setRootItem(item);
        offscreen.renderFrame();
        offscreen.renderFrame();

        const auto rectOf = [](QQuickItem* i) {
            return QRectF(i->mapToScene(QPointF(0, 0)), QSizeF(i->width(), i->height()));
        };
        const auto describe = [](const QRectF& r) {
            return u"%1,%2 %3x%4"_s.arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
        };
        const QRectF pane(-0.5, -0.5, item->width() + 1, item->height() + 1);
        auto* plot = root->findChild<QQuickItem*>(u"logPlot"_s);
        auto* controls = root->findChild<QQuickItem*>(u"logCardAi0"_s);
        auto* paneObject = root->findChild<QObject*>(u"logPane"_s);
        QVERIFY(paneObject);
        const bool docked = paneObject->property("docked").toBool();
        auto* cards = root->findChild<QQuickItem*>(u"logCards"_s);
        QVERIFY(plot && controls && cards && root->findChild<QQuickItem*>(u"logRunButton"_s));
        const QRectF p = rectOf(plot), c = rectOf(controls);
        QVERIFY2(p.width() > 0 && p.height() > 0 && c.width() > 0, qPrintable(describe(p)));
        QVERIFY2(pane.contains(p) && pane.contains(c), qPrintable(describe(p) + u" / "_s + describe(c)));
        // The controls are a column right of the display, or the dock under it (aspect rule).
        if (docked) {
            QVERIFY2(p.bottom() <= c.top() + 0.5, qPrintable(describe(p) + u" vs "_s + describe(c)));
            QVERIFY2(p.width() > p.height(), "the plot stays landscape");
        } else {
            QVERIFY2(p.right() <= c.left() + 0.5, qPrintable(describe(p) + u" vs "_s + describe(c)));
            QVERIFY(c.width() < p.width());   // the display stays the larger part
        }

        // Less text: no display title or info line; the AI cards carry the range beside the name.
        verifyNoDisplayText(root.get());
        if (QTest::currentTestFailed())
            return;
        auto* ai0 = root->findChild<QObject*>(u"logCardAi0"_s);
        QVERIFY(ai0);
        QCOMPARE(ai0->property("subtitle").toString(), u"±10 V"_s);
        QCOMPARE(ai0->property("facts").toStringList(), QStringList());

        // No "Monitoring" / "Not recording" chip (the Record button shows that); the
        // DMM card off = header only, on = function pictures + a range knob, running = the
        // function and range as facts (never a grid of disabled buttons); tools pinned and shown.
        QVERIFY(!root->findChild<QQuickItem*>(u"logRecordState"_s)->isVisible());
        auto* tools = root->findChild<QQuickItem*>(u"logTools"_s);
        QVERIFY(tools && tools->isVisible() && tools->height() > 20);
        auto* dmmFunctions = findItem(item, u"logDmmFunctions"_s);
        QVERIFY(dmmFunctions);
        QVERIFY(!dmmFunctions->isVisible());
        log.setDmmEnabled(true);
        offscreen.renderFrame();
        QVERIFY(dmmFunctions->isVisible());
        for (int i = 0; i < 5; ++i)
            QVERIFY(!findItem(item, u"logDmmFunction"_s + QString::number(i))->property("iconName").toString().isEmpty());
        QVERIFY(findItem(item, u"logDmmRange"_s)->isVisible());
        auto* dmmValue = findItem(item, u"logValueDmm"_s);
        QVERIFY(dmmValue && dmmValue->isVisible());
        auto* ai0Value = findItem(item, u"logValueAi0"_s);
        QVERIFY(ai0Value && ai0Value->isVisible());
        QCOMPARE(dmmValue->width(), ai0Value->width());   // cells of one width
        if (const QString dir = qEnvironmentVariable("MYBENCH_TEST_SHOT_DIR"); !dir.isEmpty())
            offscreen.grab().save(u"%1/log-dmm-%2.png"_s.arg(dir, QString::fromLatin1(QTest::currentDataTag())));
        log.setDmmEnabled(false);
        offscreen.renderFrame();

        // Log File tool: one Format choice; the restored ELVISmx layout shows as "ELVISmx".
        auto* fileType = root->findChild<QQuickItem*>(u"logFileType"_s);
        QVERIFY(fileType);
        QCOMPARE(fileType->property("currentIndex").toInt(), int(LogController::ElvismxFile));
        root->setProperty("tool", u"file"_s);
        offscreen.renderFrame();
        auto* filePanel = root->findChild<QQuickItem*>(u"filePanel"_s);
        QVERIFY(filePanel && filePanel->isVisible());
        // The panel floats over the display's right side (column) or the dock's left part (dock).
        QVERIFY2(pane.contains(rectOf(filePanel)), qPrintable(describe(rectOf(filePanel))));
        if (!docked)
            QVERIFY2(rectOf(filePanel).right() <= c.left() + 0.5, qPrintable(describe(rectOf(filePanel))));
        // Review aid: MYBENCH_TEST_SHOT_DIR=<dir> saves the frame with the tool panel open.
        if (const QString dir = qEnvironmentVariable("MYBENCH_TEST_SHOT_DIR"); !dir.isEmpty())
            offscreen.grab().save(u"%1/%2-%3.png"_s.arg(dir, u"log-tool"_s, QString::fromLatin1(QTest::currentDataTag())));

        if (size.width() == 1440) {
            // Running: the DMM settings are locked and named beside the card's title, not shown as
            // disabled buttons.
            log.setDmmEnabled(true);
            log.run();
            QTRY_VERIFY_WITH_TIMEOUT(log.state() == mybench::InstrumentController::Running, 5000);
            offscreen.renderFrame();
            QVERIFY(!dmmFunctions->isVisible());
            QVERIFY(!findItem(item, u"logDmmRange"_s)->isVisible());
            QCOMPARE(root->findChild<QObject*>(u"logCardDmm"_s)->property("subtitle").toString(), u"DC V · Auto"_s);
            log.stop();
            QTRY_VERIFY_WITH_TIMEOUT(log.state() == mybench::InstrumentController::Idle, 5000);
        }
        offscreen.setRootItem(nullptr);
    }
};

QTEST_MAIN(TestLogQml)
#include "tst_log_qml.moc"
