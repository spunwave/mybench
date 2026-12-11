// Generator panel layout (offscreen): one display left (both outputs in one plot),
// channel cards and the tool palette in the InstrumentColumn right, no form inspector; waveform
// pictures, the Arbitrary card's Open in Editor and the card switches drive the controller.
#include "gencontroller.h"
#include "panellayoutcheck.h"

#include <mybench/devicehub.h>
#include <mybench/offscreen.h>

#include <QHash>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QStandardPaths>
#include <QTest>

#include <memory>

using namespace Qt::StringLiterals;
using mybench::instruments::GenChannel;
using mybench::instruments::GenController;

class TestGenQml : public QObject
{
    Q_OBJECT

    struct Panel
    {
        std::unique_ptr<QQmlEngine> engine = std::make_unique<QQmlEngine>();
        std::unique_ptr<QObject> root;
        QString error;
    };

    // Repeater delegates are not QObject children of the view: search the visual item tree.
    static QQuickItem* findItem(QQuickItem* item, const QString& name)
    {
        if (!item)
            return nullptr;
        if (item->objectName() == name)
            return item;
        const auto children = item->childItems();
        for (QQuickItem* child : children) {
            if (QQuickItem* found = findItem(child, name))
                return found;
        }
        return nullptr;
    }

    static void create(Panel& p, GenController* gen)
    {
        p.engine->addImportPath(QStringLiteral(MYBENCH_QML_DIR));
        QQmlComponent component(p.engine.get());
        component.setData("import QtQuick\nimport MyBench.Instruments.Gen\nGenPanel { }\n", QUrl());
        p.root.reset(component.beginCreate(p.engine->rootContext()));
        if (!p.root) {
            p.error = component.errorString();
            return;
        }
        p.root->setProperty("controller", QVariant::fromValue(gen));
        component.completeCreate();
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        mybench::InstrumentController::setRestoreSavedSettings(false);
    }

    // LAYOUT.md sections 2 and 3: the seven target windows (aspect rule, display size, knobs in every
    // row, no clipped value, no sideways scroll), and switching a card never resizes the display.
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
        GenController gen;
        gen.initialize();
        mybench::OffscreenWindow offscreen(target.pane);
        if (!offscreen.isValid())
            QSKIP("no graphics device");
        Panel p;
        create(p, &gen);
        QVERIFY2(p.root, qPrintable(p.error));
        auto* item = qobject_cast<QQuickItem*>(p.root.get());
        offscreen.setRootItem(item);
        for (int i = 0; i < 3; ++i)
            offscreen.renderFrame();
        QString error = mybench::testing::checkPane(item, target);
        QVERIFY2(error.isEmpty(), qPrintable(target.tag + u": "_s + error));
        // Function waveform of both channels (more rows), then the Arbitrary card.
        gen.channel0()->setMode(GenChannel::Function);
        gen.channel0()->setShape(GenChannel::Square);
        gen.channel1()->setMode(GenChannel::Arbitrary);
        for (int i = 0; i < 3; ++i)
            offscreen.renderFrame();
        error = mybench::testing::checkPane(item, target);
        QVERIFY2(error.isEmpty(), qPrintable(target.tag + u" (square, arbitrary): "_s + error));
        error = mybench::testing::checkDisplayStable(item, [&] { offscreen.renderFrame(); });
        QVERIFY2(error.isEmpty(), qPrintable(target.tag + u": "_s + error));
        offscreen.setRootItem(nullptr);
    }

    void layoutAtSizes_data()
    {
        QTest::addColumn<QSize>("size");
        QTest::newRow("1440") << QSize(1440, 900);
        QTest::newRow("split") << QSize(900, 700);
        QTest::newRow("narrow") << QSize(640, 700);
    }

    // The readout lines and previews (display, left) never overlap the control column (right);
    // both channel cards, the tool palette and the Run button are laid out inside the pane, and
    // the generator view has no inspector.
    void layoutAtSizes()
    {
        QFETCH(QSize, size);
        GenController gen;
        gen.initialize();
        mybench::OffscreenWindow offscreen(size);
        if (!offscreen.isValid())
            QSKIP("no graphics device");
        Panel p;
        create(p, &gen);
        QVERIFY2(p.root, qPrintable(p.error));
        auto* item = qobject_cast<QQuickItem*>(p.root.get());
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
        const QRectF pane(0, 0, item->width(), item->height());
        QHash<QString, QRectF> rects;
        for (const auto* name : {"instrumentColumn", "genChannelCard0", "genChannelCard1", "genTools", "genRunButton",
                                 "genPlot", "previewMode", "outputPair"}) {
            auto* child = findItem(item, QString::fromLatin1(name));
            QVERIFY2(child, name);
            QVERIFY2(child->isVisible(), name);
            const QRectF r = rectOf(child);
            QVERIFY2(r.width() > 0 && r.height() > 0, qPrintable(u"%1 not laid out: %2"_s.arg(QLatin1StringView(name), describe(r))));
            if (QLatin1StringView(name) != "genChannelCard0" && QLatin1StringView(name) != "genChannelCard1" && QLatin1StringView(name) != "genTools")   // may scroll
                QVERIFY2(pane.adjusted(-0.5, -0.5, 0.5, 0.5).contains(r),
                         qPrintable(u"%1 outside the pane: %2"_s.arg(QLatin1StringView(name), describe(r))));
            rects.insert(QString::fromLatin1(name), r);
        }
        const QRectF controls = rects.value(u"instrumentColumn"_s);
        // A wide pane has the controls in a column at the right of the plot, a narrow one in the dock under it.
        const bool band = controls.top() > rects.value(u"genPlot"_s).center().y();
        if (band)
            QVERIFY(rects.value(u"genPlot"_s).bottom() <= controls.top() + 0.5);
        else
            QVERIFY(rects.value(u"genPlot"_s).right() <= controls.left() + 0.5);
        // One display for both outputs: no per-channel preview plots.
        QVERIFY(!findItem(item, u"genPreview0"_s));
        QVERIFY(!findItem(item, u"genPreview1"_s));
        // The column has the shared fixed width.
        QVERIFY(band || controls.width() == 280 || controls.width() == 256);
        // The plot stays landscape in a band.
        if (band)
            QVERIFY(rects.value(u"genPlot"_s).width() > rects.value(u"genPlot"_s).height());
        // No sentence summaries on the display: values are shown once, in the channel cards.
        QVERIFY(!findItem(item, u"readoutLine0"_s));
        QVERIFY(!findItem(item, u"readoutLine1"_s));
        QVERIFY(rects.value(u"genChannelCard0"_s).left() >= controls.left() - 0.5);
        auto* pane2 = p.root->findChild<QObject*>(u"genPane"_s);
        QVERIFY(pane2);
        QCOMPARE(pane2->property("hasInspector").toBool(), false);
        offscreen.setRootItem(nullptr);
    }

    // Waveform pictures set the channel mode/shape; the matching knob fields show; the Editor tool
    // opens the Waveform Editor view (no inspector there either).
    void picturesAndTools()
    {
        GenController gen;
        gen.initialize();
        mybench::OffscreenWindow offscreen(QSize(1440, 900));
        if (!offscreen.isValid())
            QSKIP("no graphics device");
        Panel p;
        create(p, &gen);
        QVERIFY2(p.root, qPrintable(p.error));
        auto* item = qobject_cast<QQuickItem*>(p.root.get());
        offscreen.setRootItem(item);
        offscreen.renderFrame();

        auto* card = findItem(item, u"genChannelCard0"_s);
        QVERIFY(card);
        auto* dc = findItem(card, u"waveDC"_s);
        QVERIFY(dc);
        QMetaObject::invokeMethod(dc, "clicked");
        QCOMPARE(gen.channel0()->mode(), GenChannel::Dc);
        offscreen.renderFrame();
        auto* level = findItem(card, u"levelField"_s);
        QVERIFY(level);
        QVERIFY(level->isVisible());
        auto* frequency = findItem(card, u"frequencyField"_s);
        QVERIFY(frequency);
        QVERIFY(!frequency->isVisible());

        auto* square = findItem(card, u"waveSquare"_s);
        QVERIFY(square);
        QMetaObject::invokeMethod(square, "clicked");
        QCOMPARE(gen.channel0()->mode(), GenChannel::Function);
        QCOMPARE(gen.channel0()->shape(), GenChannel::Square);
        offscreen.renderFrame();
        QVERIFY(frequency->isVisible());
        QVERIFY(findItem(card, u"dutyField"_s));
        QVERIFY(findItem(card, u"dutyField"_s)->isVisible());

        // A second click on the picked waveform sets the channel Off.
        QMetaObject::invokeMethod(square, "clicked");
        QCOMPARE(gen.channel0()->mode(), GenChannel::Off);

        // Tools: Sweep and Presets only (Arbitrary lives in the card, the editor behind its
        // Open in Editor, waveform export in the ⋯ menu: no duplicates).
        auto* tools = findItem(item, u"genTools"_s);
        QVERIFY(tools);
        QStringList ids;
        for (const QVariant& v : tools->property("model").toList())
            ids << v.toMap().value(u"id"_s).toString();
        QCOMPARE(ids, (QStringList{u"sweep"_s, u"presets"_s}));
        QMetaObject::invokeMethod(tools, "activated", Q_ARG(QString, u"sweep"_s));
        QCOMPARE(p.root->property("tool").toString(), u"sweep"_s);
        QMetaObject::invokeMethod(tools, "activated", Q_ARG(QString, u"sweep"_s));
        QCOMPARE(p.root->property("tool").toString(), QString());

        // Arb picture: the card shows the waveform source and Open in Editor, which opens the editor.
        auto* arb = findItem(card, u"waveArbitrary"_s);
        QVERIFY(arb);
        QMetaObject::invokeMethod(arb, "clicked");
        QCOMPARE(gen.channel0()->mode(), GenChannel::Arbitrary);
        offscreen.renderFrame();
        for (const auto* name : {"openWaveform", "libraryWaveform", "openInEditor", "generationMode", "interpolation",
                                 "gainField", "updateRateField"}) {
            auto* child = findItem(card, QString::fromLatin1(name));
            QVERIFY2(child && child->isVisible(), name);
        }
        QMetaObject::invokeMethod(findItem(card, u"openInEditor"_s), "clicked");
        QCOMPARE(gen.activeTab(), 1);
        QCOMPARE(p.root->findChild<QObject*>(u"genPane"_s)->property("hasInspector").toBool(), false);
        gen.setActiveTab(0);
        offscreen.renderFrame();
        offscreen.setRootItem(nullptr);
        // Teardown: the QML engine goes before the controller. The linked editor's Document card
        // asked controller.channel(i): that channel must stay C++-owned (was a double delete).
    }

    // Switching AO 1 on/off or changing its waveform never resizes the display or
    // the column; both outputs share the one plot and its time axis.
    void oneDisplayStableGeometry()
    {
        GenController gen;
        gen.initialize();
        mybench::OffscreenWindow offscreen(QSize(1440, 900));
        if (!offscreen.isValid())
            QSKIP("no graphics device");
        Panel p;
        create(p, &gen);
        QVERIFY2(p.root, qPrintable(p.error));
        auto* item = qobject_cast<QQuickItem*>(p.root.get());
        offscreen.setRootItem(item);
        offscreen.renderFrame();
        const auto rectOf = [&](const char* name) {
            QQuickItem* i = findItem(item, QString::fromLatin1(name));
            return i ? QRectF(i->mapToScene(QPointF(0, 0)), QSizeF(i->width(), i->height())) : QRectF();
        };
        const QRectF plot = rectOf("genPlot");
        const QRectF column = rectOf("instrumentColumn");
        QVERIFY(!plot.isEmpty());
        QVERIFY(!column.isEmpty());
        const auto unchanged = [&](const char* step) {
            offscreen.renderFrame();
            QVERIFY2(rectOf("genPlot") == plot, step);
            QVERIFY2(rectOf("instrumentColumn") == column, step);
        };
        gen.channel1()->setMode(GenChannel::Function);
        unchanged("AO 1 Function");
        gen.setOutput(1, true);
        unchanged("AO 1 on");
        gen.channel1()->setShape(GenChannel::Square);
        unchanged("AO 1 square (duty field)");
        gen.setOutput(1, false);
        gen.channel1()->setMode(GenChannel::Dc);
        unchanged("AO 1 DC");
        gen.channel1()->setMode(GenChannel::Off);
        unchanged("AO 1 Off");
        // Shared axis: the plot spans the slower channel's two periods.
        gen.channel1()->setMode(GenChannel::Function);
        gen.channel1()->setFrequency(10);
        offscreen.renderFrame();
        auto* plotItem = findItem(item, u"genPlot"_s);
        QVERIFY(plotItem);
        QObject* xAxis = plotItem->property("xAxis").value<QObject*>();
        QVERIFY(xAxis);
        QCOMPARE(xAxis->property("max").toDouble(), 0.2);
        QCOMPARE(gen.channel0()->previewSpan(), 0.2);
        gen.stop();
        offscreen.setRootItem(nullptr);
    }

    // Single only shows while an Arbitrary channel can play once (no permanently disabled button).
    void singleOnlyWhenItApplies()
    {
        GenController gen;
        gen.initialize();
        mybench::OffscreenWindow offscreen(QSize(1440, 900));
        if (!offscreen.isValid())
            QSKIP("no graphics device");
        Panel p;
        create(p, &gen);
        QVERIFY2(p.root, qPrintable(p.error));
        auto* item = qobject_cast<QQuickItem*>(p.root.get());
        offscreen.setRootItem(item);
        offscreen.renderFrame();
        auto* single = findItem(item, u"genSingleButton"_s);
        QVERIFY(single);
        QVERIFY(!single->isVisible());
        gen.channel1()->setMode(GenChannel::Arbitrary);
        gen.loadLibraryWaveform(1, 1);
        offscreen.renderFrame();
        QVERIFY(single->isVisible());
        offscreen.setRootItem(nullptr);
    }

    // The header switch follows the channel after a click, also when the request is refused
    // (an Arbitrary channel without a waveform cannot be switched on).
    void outputSwitchKeepsItsBinding()
    {
        GenController gen;
        gen.initialize();
        mybench::OffscreenWindow offscreen(QSize(1440, 900));
        if (!offscreen.isValid())
            QSKIP("no graphics device");
        Panel p;
        create(p, &gen);
        QVERIFY2(p.root, qPrintable(p.error));
        auto* item = qobject_cast<QQuickItem*>(p.root.get());
        offscreen.setRootItem(item);
        offscreen.renderFrame();

        gen.channel0()->setMode(GenChannel::Arbitrary);
        offscreen.renderFrame();
        auto* card = findItem(item, u"genChannelCard0"_s);
        QVERIFY(card);
        auto* sw = findItem(card, u"channelSwitch"_s);   // ChannelCard's header switch
        QVERIFY(sw);
        QVERIFY(!gen.channel0()->outputOn());
        // A click: the control flips `checked`, then emits toggled().
        sw->setProperty("checked", true);
        QMetaObject::invokeMethod(sw, "toggled");
        QVERIFY(!gen.channel0()->outputOn());           // refused: no waveform loaded
        QCOMPARE(sw->property("checked").toBool(), false);

        // Function mode: the click switches the output on; the controller switches it off again.
        gen.channel0()->setMode(GenChannel::Function);
        offscreen.renderFrame();
        sw->setProperty("checked", true);
        QMetaObject::invokeMethod(sw, "toggled");
        QVERIFY(gen.channel0()->outputOn());
        QCOMPARE(sw->property("checked").toBool(), true);
        gen.setOutput(0, false);
        QCOMPARE(sw->property("checked").toBool(), false);

        // An Off channel: the switch brings its waveform back and stays on (no spring-back).
        auto* card1 = findItem(item, u"genChannelCard1"_s);
        QVERIFY(card1);
        QCOMPARE(gen.channel1()->mode(), GenChannel::Off);
        QCOMPARE(card1->property("subtitle").toString(), u"Off"_s);
        auto* sw1 = findItem(card1, u"channelSwitch"_s);
        QVERIFY(sw1);
        sw1->setProperty("checked", true);
        QMetaObject::invokeMethod(sw1, "toggled");
        QCOMPARE(gen.channel1()->mode(), GenChannel::Function);
        QVERIFY(gen.channel1()->outputOn());
        QCOMPARE(sw1->property("checked").toBool(), true);
        gen.stop();
        offscreen.setRootItem(nullptr);
    }

    // Levels by low and high instead of amplitude and offset: the same two settings, either pair.
    void lowHighLevels()
    {
        GenController gen;
        gen.initialize();
        mybench::OffscreenWindow offscreen(QSize(1440, 900));
        if (!offscreen.isValid())
            QSKIP("no graphics device");
        Panel p;
        create(p, &gen);
        QVERIFY2(p.root, qPrintable(p.error));
        auto* item = qobject_cast<QQuickItem*>(p.root.get());
        offscreen.setRootItem(item);
        gen.channel0()->setMode(GenChannel::Function);
        gen.channel0()->setAmplitude(2.0);
        gen.channel0()->setOffset(1.0);
        offscreen.renderFrame();
        auto* card = findItem(item, u"genChannelCard0"_s);
        auto* mode = findItem(card, u"levelsMode"_s);
        auto* amplitude = findItem(card, u"amplitudeField"_s);
        auto* high = findItem(card, u"highField"_s);
        auto* low = findItem(card, u"lowField"_s);
        QVERIFY(card && mode && amplitude && high && low);
        QVERIFY(mode->isVisible() && amplitude->isVisible() && !high->isVisible());

        QMetaObject::invokeMethod(mode, "activated", Q_ARG(int, 1));
        offscreen.renderFrame();
        QVERIFY(high->isVisible() && low->isVisible() && !amplitude->isVisible());
        QCOMPARE(high->property("value").toDouble(), 2.0);
        QCOMPARE(low->property("value").toDouble(), 0.0);
        // High 3 V, low 0 V: 3 Vpp around 1.5 V.
        QMetaObject::invokeMethod(high, "valueModified", Q_ARG(double, 3.0));
        QCOMPARE(gen.channel0()->amplitude(), 3.0);
        QCOMPARE(gen.channel0()->offset(), 1.5);
        // Low dragged above high stops at high: 0 Vpp.
        QMetaObject::invokeMethod(low, "valueModified", Q_ARG(double, 4.0));
        QCOMPARE(gen.channel0()->amplitude(), 0.0);
        QCOMPARE(gen.channel0()->offset(), 3.0);

        QMetaObject::invokeMethod(mode, "activated", Q_ARG(int, 0));
        offscreen.renderFrame();
        QVERIFY(amplitude->isVisible() && !high->isVisible());
        offscreen.setRootItem(nullptr);
    }

    // Waveform Editor view: no inspector; the waveform display is the largest item, left of the
    // right column (Document and Segment cards, tool palette); tools open the floating panel;
    // Draw starts drawing a sketch; Back returns to the Generator.
    void editorView_data()
    {
        QTest::addColumn<QSize>("size");
        QTest::newRow("1440") << QSize(1440, 900);
        QTest::newRow("1024") << QSize(1024, 700);
        QTest::newRow("split") << QSize(900, 700);   // compact column
    }
    void editorView()
    {
        QFETCH(QSize, size);
        GenController gen;
        gen.initialize();
        mybench::OffscreenWindow offscreen(size);
        if (!offscreen.isValid())
            QSKIP("no graphics device");
        Panel p;
        create(p, &gen);
        QVERIFY2(p.root, qPrintable(p.error));
        auto* item = qobject_cast<QQuickItem*>(p.root.get());
        offscreen.setRootItem(item);
        gen.setActiveTab(1);
        offscreen.renderFrame();
        offscreen.renderFrame();
        QCOMPARE(p.root->findChild<QObject*>(u"genPane"_s)->property("hasInspector").toBool(), false);

        const auto rectOf = [](QQuickItem* i) {
            return QRectF(i->mapToScene(QPointF(0, 0)), QSizeF(i->width(), i->height()));
        };
        const QRectF pane(0, 0, item->width(), item->height());
        auto* plot = findItem(item, u"editorPlot"_s);
        QVERIFY(plot);
        QVERIFY(plot->isVisible());
        const QRectF plotRect = rectOf(plot);
        QVERIFY(pane.adjusted(-0.5, -0.5, 0.5, 0.5).contains(plotRect));
        for (const auto* name : {"editorTopBar", "instrumentColumn", "editorDocumentCard", "editorSegmentCard",
                                 "genTools", "backToGenerator"}) {
            auto* child = findItem(item, QString::fromLatin1(name));
            QVERIFY2(child, name);
            QVERIFY2(child->isVisible(), name);
            const QRectF r = rectOf(child);
            QVERIFY2(r.width() > 0 && r.height() > 0, name);
            QVERIFY2(plotRect.width() * plotRect.height() > r.width() * r.height(),
                     qPrintable(u"%1: plot %2x%3, part %4x%5"_s.arg(QString::fromLatin1(name)).arg(plotRect.width())
                                    .arg(plotRect.height()).arg(r.width()).arg(r.height())));
        }
        const QRectF controls = rectOf(findItem(item, u"instrumentColumn"_s));
        if (p.root->findChild<QObject*>(u"genPane"_s)->property("docked").toBool())
            QVERIFY(plotRect.bottom() <= controls.top() + 0.5);
        else
            QVERIFY(plotRect.right() <= controls.left() + 0.5);
        QVERIFY2(pane.adjusted(-0.5, -0.5, 0.5, 0.5).contains(controls), "controls column outside the pane");
        for (const auto* name : {"editorDocumentCard", "editorSegmentCard", "documentRateField"}) {
            const QRectF r = rectOf(findItem(item, QString::fromLatin1(name)));
            QVERIFY2(r.left() >= controls.left() - 0.5 && r.right() <= controls.right() + 0.5,
                     qPrintable(u"%1 wider than the column"_s.arg(QLatin1StringView(name))));
        }
        // No in-display menu bar (File / Edit / Help) and no menu item overrides.
        QVERIFY(!findItem(item, u"editorFileMenu"_s));

        auto* tools = findItem(item, u"genTools"_s);
        QVERIFY(tools);
        auto* panel = findItem(item, u"editorToolPanel"_s);
        QVERIFY(panel);
        QVERIFY(!panel->isVisible());
        for (const auto* id : {"functions", "import", "export", "display", "scale", "info"}) {
            QMetaObject::invokeMethod(tools, "activated", Q_ARG(QString, QString::fromLatin1(id)));
            offscreen.renderFrame();
            QVERIFY2(panel->isVisible(), id);
            QVERIFY2(!panel->property("title").toString().isEmpty(), id);
        }
        QMetaObject::invokeMethod(tools, "activated", Q_ARG(QString, u"info"_s));   // second click closes
        QVERIFY(!panel->isVisible());

        // Functions: picking a library function makes the selection a component of that function.
        QMetaObject::invokeMethod(tools, "activated", Q_ARG(QString, u"functions"_s));
        auto* view = findItem(item, u"editorView"_s);
        QVERIFY(view);
        QVERIFY(QMetaObject::invokeMethod(view, "applyFunction", Q_ARG(int, 0), Q_ARG(int, 2)));
        QCOMPARE(gen.editor()->selectionKind(), 2);
        QCOMPARE(gen.editor()->componentType(), 0);
        QCOMPARE(gen.editor()->libraryFunction(), 2);

        // Draw: a sketch component, drawing on.
        QMetaObject::invokeMethod(tools, "activated", Q_ARG(QString, u"draw"_s));
        QVERIFY(gen.editor()->drawMode());
        QCOMPARE(gen.editor()->componentType(), 2);
        QMetaObject::invokeMethod(tools, "activated", Q_ARG(QString, u"draw"_s));
        QVERIFY(!gen.editor()->drawMode());

        auto* back = findItem(item, u"backToGenerator"_s);
        QVERIFY(back);
        QMetaObject::invokeMethod(back, "clicked");
        QCOMPARE(gen.activeTab(), 0);
        offscreen.setRootItem(nullptr);
    }
};

QTEST_MAIN(TestGenQml)
#include "tst_gen_qml.moc"
