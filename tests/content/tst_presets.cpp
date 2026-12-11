// The lab presets shipped with the app (presets/*.mybench, embedded as :/mybench/presets): every file
// is embedded and parses, is listed for the File menu, and loading it opens the right instruments
// with the right settings. Fails on a file that is missing from the app, unparsable, or wrong.
#include <mybench/devicehub.h>
#include <mybench/instrumentcontroller.h>
#include <mybench/instrumentregistry.h>
#include <mybench/sessionmanager.h>

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using mybench::InstrumentController;
using mybench::InstrumentRegistry;
using mybench::SessionManager;

void registerBuiltInstruments(mybench::InstrumentRegistry& registry);   // generated, as in the app

namespace {

QVariant property(QObject* object, const char* name)
{
    return object->property(name);
}

// One expectation: an instrument's property (a "channel0.enabled" style path) equals a value.
struct Expect {
    QString instrument;
    QString path;
    QVariant value;
};

struct PresetCase {
    QString id;
    QString selected;   // the pane shown
    QString beside;     // the pane beside it ("" = none)
    QList<Expect> settings;
};

const QList<PresetCase>& cases()
{
    static const QList<PresetCase> list{
        {u"tv3-resistors"_s, u"dmm"_s, {},
         {{u"dmm"_s, u"selectedFunction"_s, u"Resistance"_s}, {u"dmm"_s, u"autoRange"_s, true}}},
        {u"tv3-gain"_s, u"scope"_s, u"gen"_s,
         {{u"gen"_s, u"channel0.mode"_s, u"Function"_s},
          {u"gen"_s, u"channel0.shape"_s, u"Sine"_s},
          {u"gen"_s, u"channel0.frequency"_s, 5000.0},
          {u"gen"_s, u"channel0.amplitude"_s, 1.0},
          {u"gen"_s, u"channel1.mode"_s, u"Off"_s},
          {u"scope"_s, u"channel0.enabled"_s, true},
          {u"scope"_s, u"channel1.enabled"_s, true},
          {u"scope"_s, u"timePerDiv"_s, 5e-5}}},
        {u"tv3-lowpass"_s, u"bode"_s, {},
         {{u"bode"_s, u"startFrequency"_s, 100.0}, {u"bode"_s, u"stopFrequency"_s, 10000.0},
          {u"bode"_s, u"showCutoffMarkers"_s, true}}},
        {u"tv3-highpass"_s, u"bode"_s, {},
         {{u"bode"_s, u"startFrequency"_s, 10.0}, {u"bode"_s, u"stopFrequency"_s, 1000.0},
          {u"bode"_s, u"showCutoffMarkers"_s, true}}},
    };
    return list;
}

QVariant read(QObject* object, const QString& path)
{
    const QStringList parts = path.split(u'.');
    for (int i = 0; i + 1 < parts.size(); ++i) {
        object = property(object, qPrintable(parts[i])).value<QObject*>();
        if (!object)
            return {};
    }
    return property(object, qPrintable(parts.last()));
}

// Enums read back as ints: compare through their key when the expectation is a string.
bool matches(QObject* object, const QString& path, const QVariant& expected)
{
    const QStringList parts = path.split(u'.');
    QObject* owner = object;
    for (int i = 0; i + 1 < parts.size(); ++i)
        owner = property(owner, qPrintable(parts[i])).value<QObject*>();
    if (!owner)
        return false;
    const QVariant actual = property(owner, qPrintable(parts.last()));
    if (expected.typeId() == QMetaType::QString) {
        const int index = owner->metaObject()->indexOfProperty(qPrintable(parts.last()));
        const QMetaProperty meta = owner->metaObject()->property(index);
        if (meta.isEnumType())
            return QString::fromLatin1(meta.enumerator().valueToKey(actual.toInt())) == expected.toString();
        return actual.toString() == expected.toString();
    }
    if (expected.typeId() == QMetaType::Double)
        return qFuzzyCompare(actual.toDouble(), expected.toDouble());
    return actual == expected;
}

}  // namespace

class TstPresets : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        InstrumentController::setRestoreSavedSettings(false);
        mybench::DeviceHub::instance()->select(u"sim:0"_s);
        QVERIFY(mybench::DeviceHub::instance()->isConnected());
    }

    void sourceFilesAreShippedAndParse()
    {
        const QDir source(QStringLiteral(MYBENCH_SOURCE_DIR "/presets"));
        const QStringList files = source.entryList({u"*.mybench"_s}, QDir::Files, QDir::Name);
        QVERIFY2(!files.isEmpty(), "no preset files in presets/");
        QStringList ids;
        for (const PresetCase& c : cases())
            ids.append(c.id + u".mybench"_s);
        ids.sort();
        QCOMPARE(files, ids);   // a new file needs an expectation here, a removed one fails here
        for (const QString& file : files) {
            QFile in(source.filePath(file));
            QVERIFY2(in.open(QIODevice::ReadOnly), qPrintable(file));
            QJsonParseError error;
            const QJsonDocument document = QJsonDocument::fromJson(in.readAll(), &error);
            QVERIFY2(document.isObject(), qPrintable(file + u": "_s + error.errorString()));
            const QJsonObject root = document.object();
            QCOMPARE(root.value(u"format"_s).toString(), u"mybench-session"_s);
            QVERIFY(root.value(u"version"_s).toInt() >= 1);
            QVERIFY2(!root.value(u"preset"_s).toObject().value(u"title"_s).toString().isEmpty(), qPrintable(file));
            QVERIFY2(!root.value(u"preset"_s).toObject().value(u"description"_s).toString().isEmpty(), qPrintable(file));
            QVERIFY(QFile::exists(u":/mybench/presets/"_s + file));   // embedded in the app
        }
    }

    void listedForTheMenu()
    {
        const QVariantList list = SessionManager::instance()->labPresets();
        QCOMPARE(list.size(), qsizetype(cases().size()));
        for (qsizetype i = 0; i < list.size(); ++i) {
            const QVariantMap entry = list[i].toMap();
            QVERIFY(!entry.value(u"title"_s).toString().isEmpty());
            QVERIFY(entry.value(u"course"_s).toString().contains(u"5EPC0"_s));
            QVERIFY(!entry.value(u"description"_s).toString().isEmpty());
        }
    }

    void loadingOpensTheRightInstruments_data()
    {
        QTest::addColumn<int>("index");
        for (int i = 0; i < cases().size(); ++i)
            QTest::newRow(qPrintable(cases()[i].id)) << i;
    }

    void loadingOpensTheRightInstruments()
    {
        QFETCH(int, index);
        const PresetCase& c = cases()[index];
        SessionManager* sessions = SessionManager::instance();
        QVERIFY2(sessions->loadPreset(c.id), qPrintable(sessions->lastError()));
        QVERIFY(!sessions->currentFile().isValid());   // unnamed: Save asks for a name
        QVERIFY(!sessions->isModified());
        const QVariantMap layout = sessions->workspace();
        QCOMPARE(layout.value(u"selected"_s).toString(), c.selected);
        QCOMPARE(layout.value(u"beside"_s).toString(), c.beside);
        for (const Expect& e : c.settings) {
            InstrumentController* controller = InstrumentRegistry::instance()->controller(e.instrument);
            QVERIFY2(controller, qPrintable(e.instrument));
            QVERIFY2(matches(controller, e.path, e.value),
                     qPrintable(u"%1: %2.%3 is %4, expected %5"_s.arg(c.id, e.instrument, e.path,
                                                                     read(controller, e.path).toString(), e.value.toString())));
        }
        // Instruments never start on open.
        for (const auto& d : InstrumentRegistry::instance()->descriptors()) {
            if (InstrumentController* controller = InstrumentRegistry::instance()->controller(d.id))
                QVERIFY2(!controller->isRunning(), qPrintable(c.id + u" started "_s + d.id));
        }
    }

    void aPresetDoesNotLeakIntoTheNext()
    {
        SessionManager* sessions = SessionManager::instance();
        QVERIFY(sessions->loadPreset(u"tv3-gain"_s));
        QVERIFY(sessions->loadPreset(u"tv3-resistors"_s));
        auto* scope = InstrumentRegistry::instance()->controller(u"scope"_s);
        QVERIFY(!read(scope, u"channel1.enabled"_s).toBool());   // back to the default
    }

    void unknownPresetFails()
    {
        SessionManager* sessions = SessionManager::instance();
        QVERIFY(!sessions->loadPreset(u"nope"_s));
        QVERIFY(!sessions->loadPreset(u"../presets/tv3-gain"_s));
        QVERIFY(!sessions->lastError().isEmpty());
    }
};

int main(int argc, char* argv[])
{
    QGuiApplication app(argc, argv);
    QTemporaryDir settingsFolder;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsFolder.path());
    QCoreApplication::setOrganizationName(u"MYBENCH content tests"_s);
    QCoreApplication::setApplicationName(u"content-presets"_s);
    registerBuiltInstruments(*InstrumentRegistry::instance());
    TstPresets test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_presets.moc"
