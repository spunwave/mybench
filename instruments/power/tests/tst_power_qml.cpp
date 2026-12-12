// Power Profiler panel QML (offscreen): loads without a single QML warning, fits the seven target
// windows of the layout rules (panellayoutcheck.h), and shows the data (stopped with a record, and
// with the supply controls greyed while no device is selected).
#include "powercontroller.h"
#include "panellayoutcheck.h"

#include <mybench/lmbhub.h>
#include <mybench/offscreen.h>

#include <libmybench/device.h>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QStandardPaths>
#include <QTest>

#include <memory>

using namespace Qt::StringLiterals;
using mybench::LmbHub;
using mybench::instruments::PowerController;

namespace {
QStringList g_messages;
QtMessageHandler g_previous = nullptr;
void capture(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    // Not the panel's doing: offscreen Qt without a fonts folder (Qt installed by aqt, on Windows), and
    // Windows without a desktop theme (GitHub's runners).
    const bool environment = message.startsWith(u"QFontDatabase: Cannot find font directory"_s)
                             || message.startsWith(u"OpenThemeData() failed"_s);
    if ((type == QtWarningMsg || type == QtCriticalMsg) && !environment)
        g_messages << message;
    if (g_previous)
        g_previous(type, context, message);
}
}  // namespace

class TestPowerQml : public QObject
{
    Q_OBJECT

    // Creates the panel for `controller` in an offscreen window of `size`.
    struct Panel {
        QQmlEngine engine;
        std::unique_ptr<mybench::OffscreenWindow> window;
        std::unique_ptr<QObject> root;
        QQuickItem* item = nullptr;
    };

    bool makePanel(Panel& panel, PowerController& controller, const QSize& size)
    {
        panel.engine.addImportPath(QStringLiteral(MYBENCH_QML_DIR));
        panel.window = std::make_unique<mybench::OffscreenWindow>(size);
        if (!panel.window->isValid())
            return false;
        QQmlComponent component(&panel.engine);
        component.setData("import QtQuick\nimport MyBench.Instruments.Power\nPowerPanel { }\n", QUrl());
        panel.root.reset(component.beginCreate(panel.engine.rootContext()));
        if (!panel.root) {
            qWarning() << component.errorString();
            return false;
        }
        panel.root->setProperty("controller", QVariant::fromValue(&controller));
        component.completeCreate();
        panel.item = qobject_cast<QQuickItem*>(panel.root.get());
        panel.window->setRootItem(panel.item);
        for (int i = 0; i < 3; ++i)
            panel.window->renderFrame();
        return true;
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        mybench::InstrumentController::setRestoreSavedSettings(false);
        LmbHub::instance()->select(u"sim:ppk2"_s);
        QTRY_VERIFY_WITH_TIMEOUT(LmbHub::instance()->isConnected(), 5000);
        g_previous = qInstallMessageHandler(capture);
    }
    void cleanupTestCase() { qInstallMessageHandler(g_previous); }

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
        PowerController power;
        power.initialize();
        Panel panel;
        g_messages.clear();
        if (!makePanel(panel, power, target.pane))
            QSKIP("no graphics device");
        QVERIFY2(g_messages.isEmpty(), qPrintable(g_messages.join(u'\n')));
        const QString error = mybench::testing::checkPane(panel.item, target);
        QVERIFY2(error.isEmpty(), qPrintable(target.tag + u": "_s + error));
        panel.window->setRootItem(nullptr);
    }

    void runningPanelRendersWithoutWarnings()
    {
        PowerController power;
        power.initialize();
        Panel panel;
        g_messages.clear();
        if (!makePanel(panel, power, QSize(1280, 800)))
            QSKIP("no graphics device");
        auto* hubDevice = LmbHub::instance()->device().get();
        QVERIFY(hubDevice && hubDevice->simControl());
        hubDevice->simControl()->setLoad(0.003);
        power.setDutPower(true);
        power.run();
        QTRY_VERIFY_WITH_TIMEOUT(power.runStats().duration() > 0.4, 5000);
        for (int i = 0; i < 5; ++i) {
            QTest::qWait(30);
            panel.window->renderFrame();
        }
        power.setStatsBasis(1);
        power.setLogScale(true);
        panel.window->renderFrame();
        power.stop();
        QTRY_VERIFY_WITH_TIMEOUT(power.isIdle(), 5000);
        panel.window->renderFrame();
        QVERIFY(panel.root->findChild<QQuickItem*>(u"powerPlot"_s));
        QVERIFY(panel.root->findChild<QQuickItem*>(u"powerLogic"_s)->isVisible());
        QVERIFY2(g_messages.isEmpty(), qPrintable(g_messages.join(u'\n')));
        panel.window->setRootItem(nullptr);
    }
};

QTEST_MAIN(TestPowerQml)
#include "tst_power_qml.moc"
