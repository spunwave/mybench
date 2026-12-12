// bench::lmb, the adapter over libmybench's device model, against the simulated PPK2 (sim:ppk2):
// enumeration, open and close, the facets, the status -> DeviceError mapping, gaps on the timeline
// and a disconnect. Nothing here is specific to the PPK2 except the simulator's own controls.
#include <bench/lmb.h>

#include <libmybench/device.h>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;
using bench::lmb::Context;
using bench::lmb::Facet;
using mydaq::DeviceError;

class TestLmb : public QObject
{
    Q_OBJECT

    template <typename F>
    static DeviceError::Code codeOf(F&& fn)
    {
        try {
            fn();
        } catch (const DeviceError& error) {
            return error.code();
        }
        return DeviceError::Code(-1);
    }

private slots:
    // The build tree's plugins are for executables of that tree only: an installed app must never
    // load a library from the path its build machine happened to use.
    void buildTreePluginsOnlyInsideTheTree()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QDir dir(root.path());
        for (const char* d : {"build/plugins", "build/app", "build-2/app", "installed/bin", "empty/app"})
            QVERIFY(dir.mkpath(QString::fromLatin1(d)));
        const QString build = dir.filePath(u"build"_s);
        const QString plugins = QDir::toNativeSeparators(QDir(build).canonicalPath() + u"/plugins"_s);
        QCOMPARE(Context::pluginDirOfBuild(dir.filePath(u"build/app"_s), build), plugins);
        QCOMPARE(Context::pluginDirOfBuild(build, build), plugins);
        QCOMPARE(Context::pluginDirOfBuild(dir.filePath(u"installed/bin"_s), build), QString());
        QCOMPARE(Context::pluginDirOfBuild(dir.filePath(u"build-2/app"_s), build), QString());   // same prefix
        QCOMPARE(Context::pluginDirOfBuild(root.path(), build), QString());                      // its parent
        QCOMPARE(Context::pluginDirOfBuild(QString(), build), QString());
        QCOMPARE(Context::pluginDirOfBuild(dir.filePath(u"build/app"_s), dir.filePath(u"gone"_s)), QString());
        QCOMPARE(Context::pluginDirOfBuild(dir.filePath(u"empty/app"_s), dir.filePath(u"empty"_s)), QString());
        // This test runs from its build tree.
        QVERIFY(!Context::pluginDirs().isEmpty());
    }

    void pluginThatDoesNotLoadIsReported()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
#if defined(Q_OS_WIN)
        const QString suffix = u".dll"_s;
#else
        const QString suffix = u".so"_s;
#endif
        // Not libraries at all; the second is no plugin by its name (as libusb-1.0.dll next to one).
        // Nor is a broken copy of a plugin that loads from another folder a failure.
        for (const QString& name : {u"lmb-broken"_s, u"other"_s, u"lmb-ppk2"_s}) {
            QFile file(root.filePath(name + suffix));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("not a library");
        }
        const QByteArray before = qgetenv("LMB_PLUGIN_PATH");
        qputenv("LMB_PLUGIN_PATH", QDir::toNativeSeparators(root.path()).toUtf8());
        Context context;
        if (before.isEmpty())
            qunsetenv("LMB_PLUGIN_PATH");
        else
            qputenv("LMB_PLUGIN_PATH", before);
        const auto failed = context.failedPlugins();
        QCOMPARE(failed.size(), 1);
        QVERIFY(failed.first().path.endsWith(u"lmb-broken"_s + suffix));
        QVERIFY(failed.first().status < 0);
        QVERIFY(context.loadedPlugin(u"ppk2"_s));   // the others still load
    }

    void enumerateListsTheSimulator()
    {
        Context context;
        const auto devices = context.enumerate();
        const auto it = std::find_if(devices.begin(), devices.end(), [](const auto& d) { return d.id == u"sim:ppk2"_s; });
        QVERIFY(it != devices.end());
        QVERIFY(it->simulated);
        QCOMPARE(it->family, u"ppk2"_s);
        QVERIFY(it->has(Facet::PowerSupply));
        QVERIFY(it->has(Facet::CurrentStream));
        QVERIFY(it->has(Facet::LogicInput));
        QVERIFY(!it->has(Facet::AnalogInput));
        QCOMPARE(it->facetNames(), (QStringList{u"power-supply"_s, u"current-stream"_s, u"logic-input"_s, u"sim-control"_s}));
        QVERIFY(context.enumerate(true).isEmpty() || !context.enumerate(true).first().simulated);
    }

    void facetNamesRoundTrip()
    {
        Facet f;
        QVERIFY(bench::lmb::facetFromName(u"current-stream"_s, &f));
        QCOMPARE(int(f), int(Facet::CurrentStream));
        QVERIFY(!bench::lmb::facetFromName(u"nonsense"_s, &f));
    }

    void openGivesTheFacets()
    {
        Context context;
        const auto dev = context.open(u"sim:ppk2"_s);
        QVERIFY(dev->isConnected());
        QCOMPARE(dev->info().id, u"sim:ppk2"_s);
        QVERIFY(dev->powerSupply());
        QVERIFY(dev->currentStream());
        QVERIFY(dev->logicInput());
        const auto info = dev->powerSupply()->info();
        QVERIFY(info.hasInternal && info.hasExternal);
        QVERIFY(info.minVolts > 0 && info.maxVolts > info.minVolts);
        QCOMPARE(dev->currentStream()->info().sampleRateHz, 100000.0);
        QCOMPARE(dev->logicInput()->info().lines, 8u);
    }

    void secondOpenIsBusy_andReopenAfterClose()
    {
        Context context;
        auto dev = context.open(u"sim:ppk2"_s);
        QCOMPARE(codeOf([&] { context.open(u"sim:ppk2"_s); }), DeviceError::ResourceBusy);
        dev.reset();   // closes
        QVERIFY(context.open(u"sim:ppk2"_s)->isConnected());
    }

    void unknownIdIsNotConnected()
    {
        Context context;
        QCOMPARE(codeOf([&] { context.open(u"nothing:here"_s); }), DeviceError::NotConnected);
    }

    void statusMapping()
    {
        QCOMPARE(bench::lmb::statusToCode(LMB_ERR_BUSY), DeviceError::ResourceBusy);
        QCOMPARE(bench::lmb::statusToCode(LMB_ERR_ACCESS), DeviceError::AccessDenied);
        QCOMPARE(bench::lmb::statusToCode(LMB_ERR_DISCONNECTED), DeviceError::NotConnected);
        QCOMPARE(bench::lmb::statusToCode(LMB_ERR_OVERFLOW), DeviceError::Overflow);
        QCOMPARE(bench::lmb::statusToCode(LMB_ERR_TIMEOUT), DeviceError::Timeout);
        QCOMPARE(bench::lmb::statusToCode(LMB_ERR_IO), DeviceError::UsbError);
        QCOMPARE(bench::lmb::statusToCode(LMB_ERR_UNSUPPORTED), DeviceError::NotSupported);
        QCOMPARE(bench::lmb::statusToCode(LMB_ERR_NO_FACET), DeviceError::NotSupported);
        QCOMPARE(bench::lmb::statusToCode(LMB_ERR_STATE), DeviceError::InvalidConfig);
        QCOMPARE(bench::lmb::statusToCode(LMB_ERR_INVALID_ARG), DeviceError::InvalidConfig);
        QCOMPARE(bench::lmb::statusToCode(LMB_ERR_NOT_FOUND), DeviceError::NotConnected);
        QCOMPARE(bench::lmb::statusToCode(LMB_ERR_ABI), DeviceError::Generic);
        QVERIFY(bench::lmb::statusMessage(LMB_ERR_ACCESS, u"open"_s).contains(u"permission"_s));
        QVERIFY(codeOf([] { bench::lmb::check(LMB_OK); }) == DeviceError::Code(-1));   // OK throws nothing
    }

    void supplyRulesComeThroughAsErrors()
    {
        Context context;
        const auto dev = context.open(u"sim:ppk2"_s);
        auto* supply = dev->powerSupply();
        // The DUT cannot be switched before a mode and a voltage exist.
        QCOMPARE(codeOf([&] { supply->setOutput(true); }), DeviceError::InvalidConfig);
        supply->setMode(bench::lmb::SupplyMode::Internal);
        const double applied = supply->setVoltage(100.0);   // clamped to the range
        QCOMPARE(applied, supply->info().maxVolts);
        supply->setOutput(true);
        const auto state = supply->state();
        QVERIFY(state.outputOn);
        QCOMPARE(state.mode, bench::lmb::SupplyMode::Internal);
        // Mode and voltage are frozen while a stream runs.
        dev->currentStream()->start();
        QCOMPARE(codeOf([&] { supply->setVoltage(3.0); }), DeviceError::InvalidConfig);
        dev->currentStream()->stop();
    }

    void streamIsContiguousAndReportsGaps()
    {
        Context context;
        const auto dev = context.open(u"sim:ppk2"_s);
        QVERIFY(dev->simControl());
        dev->simControl()->setLoad(0.002);
        dev->powerSupply()->setMode(bench::lmb::SupplyMode::External);
        dev->powerSupply()->setVoltage(3.3);
        dev->powerSupply()->setOutput(true);   // with the DUT gate open no current flows, as on the real unit
        auto* stream = dev->currentStream();
        QVERIFY(codeOf([&] { stream->read(10, 0); }) == DeviceError::InvalidConfig);   // not started
        stream->start();
        quint64 next = 0;
        size_t total = 0;
        bool dropped = false;
        quint64 lostSeen = 0;
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < 400) {
            const auto block = stream->read(4096, 20);
            if (block.amps.empty())
                continue;
            const auto idx = block.indexes();
            for (size_t k = 0; k < idx.size(); ++k) {
                QVERIFY2(idx[k] >= next, "indexes never go back");
                if (idx[k] > next) {
                    QVERIFY(block.flags[k] & bench::lmb::kSampleGap);
                    lostSeen += idx[k] - next;
                }
                next = idx[k] + 1;
                QVERIFY(std::abs(block.amps[k] - 0.002) < 0.002 * 0.05);
            }
            total += idx.size();
            if (!dropped && total > 20000) {
                dev->simControl()->drop(650);   // not a multiple of 64: the wire counter would hide that
                dropped = true;
            }
        }
        stream->stop();
        QVERIFY(total > 10000);
        QVERIFY2(lostSeen > 0, "the injected loss shows as a gap in the timeline");
        QVERIFY(stream->stats().gaps >= 1 || stream->stats().lost > 0);
    }

    void disconnectSurfacesAsNotConnected()
    {
        Context context;
        const auto dev = context.open(u"sim:ppk2"_s);
        dev->currentStream()->start();
        QVERIFY(dev->isConnected());
        dev->simControl()->disconnect();
        QVERIFY(!dev->isConnected());
        QCOMPARE(codeOf([&] { dev->currentStream()->read(10, 10); }), DeviceError::NotConnected);
        QCOMPARE(codeOf([&] { dev->powerSupply()->setOutput(false); }), DeviceError::NotConnected);
        dev->simControl()->reconnect();   // the same open device works again
        QVERIFY(dev->isConnected());
        dev->currentStream()->stop();
        QVERIFY(codeOf([&] { dev->powerSupply()->setOutput(false); }) == DeviceError::Code(-1));   // no error
    }

    void simulatorHasTheSimControlFacet()
    {
        Context context;
        const auto devices = context.enumerate();
        const auto sim = std::find_if(devices.begin(), devices.end(), [](const bench::lmb::DeviceInfo& d) { return d.id == u"sim:ppk2"_s; });
        QVERIFY(sim != devices.end());
        QVERIFY(sim->has(bench::lmb::Facet::SimControl));
        QVERIFY(sim->facetNames().contains(u"sim-control"_s));
        const auto dev = context.open(u"sim:ppk2"_s);
        QVERIFY(dev->simControl());
        // The controls validate: a negative load is refused with an error, not ignored.
        QCOMPARE(codeOf([&] { dev->simControl()->setLoad(-1); }), DeviceError::InvalidConfig);
        dev->simControl()->setLoadPulses(0.0005, 0.005, 0.01, 0.5);
    }

    void pollEventsReportArrivalAndStatus()
    {
        Context context;
        auto events = context.pollEvents();   // the first poll: everything present arrives
        const auto arrived = std::count_if(events.begin(), events.end(), [](const auto& e) { return e.type == bench::lmb::Event::Arrived; });
        QVERIFY(arrived >= 1);
        QVERIFY(std::any_of(events.begin(), events.end(), [](const auto& e) { return e.info.id == u"sim:ppk2"_s; }));
        QVERIFY(context.pollEvents().isEmpty());   // nothing changed

        const auto dev = context.open(u"sim:ppk2"_s);
        QVERIFY(context.pollEvents().isEmpty());
        dev->simControl()->disconnect();
        events = context.pollEvents();
        QCOMPARE(events.size(), 1);
        QCOMPARE(events[0].type, bench::lmb::Event::Status);
        QVERIFY(!events[0].connected);
        QCOMPARE(events[0].info.id, u"sim:ppk2"_s);
        dev->simControl()->reconnect();
        events = context.pollEvents();
        QCOMPARE(events.size(), 1);
        QVERIFY(events[0].connected);
    }
};

QTEST_GUILESS_MAIN(TestLmb)
#include "tst_lmb.moc"
