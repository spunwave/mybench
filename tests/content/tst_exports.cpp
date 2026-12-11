// Exports of every instrument, against the simulator: the data file (CSV, TSV and the instrument's own
// formats) with its header and rows, the display as PNG (right size, not blank, with the settings
// table and with ink saver), as PDF (a real document, one page, landscape and portrait) and through the
// print path written to a PDF file. The panel is the real one, rendered offscreen; grabToImage() does
// not work in such windows, so the frame is grabbed with OffscreenWindow::grab() and handed to the
// same DataExport functions the panel's Export Image / PDF / Print end up in.
#include <mybench/dataexport.h>
#include <mybench/devicehub.h>
#include <mybench/instrumentcontroller.h>
#include <mybench/instrumentregistry.h>
#include <mybench/offscreen.h>

#include <mydaq/sim_device.h>

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using mybench::DataExport;
using mybench::InstrumentController;
using mybench::InstrumentRegistry;

void registerBuiltInstruments(mybench::InstrumentRegistry& registry);   // generated, as in the app

namespace {

QByteArray readAll(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// More than a flat colour: at least `fraction` of the pixels differ from the most common colour,
// and there are many distinct colours (text, grid and trace anti-aliasing give hundreds).
bool notBlank(const QImage& image, double fraction = 0.002)
{
    QHash<QRgb, int> counts;
    for (int y = 0; y < image.height(); y += 2)
        for (int x = 0; x < image.width(); x += 2)
            ++counts[image.pixel(x, y)];
    int most = 0;
    qsizetype total = 0;
    for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
        most = std::max(most, it.value());
        total += it.value();
    }
    return counts.size() >= 8 && double(total - most) / double(total) >= fraction;
}

struct PdfInfo {
    int pages = 0;
    double width = 0, height = 0;   // points
};

PdfInfo inspectPdf(const QString& path, QString* why)
{
    const QByteArray bytes = readAll(path);
    PdfInfo info;
    if (!bytes.startsWith("%PDF-")) {
        *why = u"not a PDF"_s;
        return info;
    }
    if (!bytes.trimmed().endsWith("%%EOF"))
        *why = u"no %%EOF: truncated"_s;
    static const QRegularExpression page(u"/Type\\s*/Page(?![s\\w])"_s);
    const QString text = QString::fromLatin1(bytes);
    for (auto it = page.globalMatch(text); it.hasNext(); it.next())
        ++info.pages;
    static const QRegularExpression box(u"/MediaBox\\s*\\[\\s*0\\s+0\\s+([0-9.]+)\\s+([0-9.]+)\\s*\\]"_s);
    const auto m = box.match(text);
    if (m.hasMatch()) {
        info.width = m.captured(1).toDouble();
        info.height = m.captured(2).toDouble();
    }
    return info;
}

}  // namespace

class TstExports : public QObject
{
    Q_OBJECT

    QQmlEngine m_engine;
    std::unique_ptr<mybench::OffscreenWindow> m_window;
    QTemporaryDir m_dir;

    QString path(const QString& name) const { return m_dir.filePath(name); }

    // The real panel of `id` in the offscreen window, grabbed after a few frames.
    QImage grabPanel(const QString& id, QSize* displaySize)
    {
        InstrumentRegistry* registry = InstrumentRegistry::instance();
        const mybench::InstrumentDescriptor* descriptor = registry->descriptor(id);
        InstrumentController* controller = registry->controller(id);
        QQmlComponent component(&m_engine, descriptor->panelUrl());
        for (int i = 0; i < 1000 && component.isLoading(); ++i)
            QTest::qWait(10);
        if (component.isError()) {
            qWarning().noquote() << component.errorString();
            return {};
        }
        QQuickItem root;
        m_window->setRootItem(&root, false);
        root.setSize(QSizeF(m_window->size()));
        std::unique_ptr<QObject> object(component.beginCreate(m_engine.rootContext()));
        auto* panel = qobject_cast<QQuickItem*>(object.get());
        if (!panel)
            return {};
        panel->setProperty("controller", QVariant::fromValue(controller));
        panel->setProperty("focused", true);
        panel->setParentItem(&root);
        panel->setSize(QSizeF(m_window->size()));
        component.completeCreate();
        for (int i = 0; i < 12; ++i) {
            m_window->renderFrame();
            QTest::qWait(20);
        }
        if (auto* display = panel->property("displayArea").value<QQuickItem*>())
            *displaySize = display->size().toSize();
        const QImage image = m_window->grab();
        m_window->setRootItem(nullptr, false);
        return image;
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        InstrumentController::setRestoreSavedSettings(false);
        m_engine.addImportPath(QStringLiteral(MYBENCH_QML_DIR));
        QVERIFY(m_dir.isValid());
        m_window = std::make_unique<mybench::OffscreenWindow>(QSize(1280, 800));
        if (!m_window->isValid())
            QSKIP("no graphics device for the offscreen window");
        mybench::DeviceHub::instance()->select(u"sim:0"_s);
        QTRY_VERIFY(mybench::DeviceHub::instance()->isConnected());
        QQmlComponent component(&m_engine);
        component.setData("import QtQuick\nimport MyBench.Controls\nQtObject { Component.onCompleted: { Theme.mode = \"dark\"; Theme.animations = false } }\n", QUrl());
        static std::unique_ptr<QObject> setup;
        setup.reset(component.create());
        QVERIFY2(setup, qPrintable(component.errorString()));
    }

    void everyInstrumentExports_data()
    {
        QTest::addColumn<QString>("id");
        for (const auto& d : InstrumentRegistry::instance()->descriptors())
            QTest::newRow(qPrintable(d.id)) << d.id;
    }

    void everyInstrumentExports()
    {
        QFETCH(QString, id);
        InstrumentRegistry* registry = InstrumentRegistry::instance();
        InstrumentController* controller = registry->controller(id);
        QVERIFY(controller);
        DataExport* exporter = DataExport::instance();
        registry->resetAllForSession();   // what the previous instrument left (DIO lines driven, ...)

        // --- Some data on the simulator. A floating DIO line gives the counter a 0.5 Hz signal at best:
        // put a 1 kHz clock on its input line (DIO 1).
        auto sim = mybench::DeviceHub::instance()->simulator();
        auto restoreLine = qScopeGuard([&] { sim->setDigitalSource(1, {}); });
        if (id == u"ctr"_s) {
            mydaq::SimDigitalSource clock;
            clock.kind = mydaq::SimDigitalSource::Kind::Clock;
            clock.frequency = 1000.0;
            sim->setDigitalSource(1, clock);
        }
        controller->run();
        QTRY_VERIFY_WITH_TIMEOUT(controller->hasData(), 60000);
        QTest::qWait(200);
        controller->stop();
        QTRY_VERIFY_WITH_TIMEOUT(controller->isIdle(), 30000);

        // --- Data files: CSV, TSV and the instrument's own formats.
        QVERIFY2(!controller->exportMetadata().isEmpty(), "no settings lines for the PDF settings table");
        QStringList extensions{u"csv"_s, u"tsv"_s};
        for (const QString& filter : exporter->nameFiltersFor(id)) {
            static const QRegularExpression ext(u"\\*\\.(\\w+)"_s);
            for (auto it = ext.globalMatch(filter); it.hasNext();)
                if (const QString e = it.next().captured(1); !extensions.contains(e))
                    extensions.append(e);
        }
        for (const QString& extension : std::as_const(extensions)) {
            const QString file = path(id + u"."_s + extension);
            QVERIFY2(controller->exportData(QUrl::fromLocalFile(file)), qPrintable(file));
            const QString text = QString::fromUtf8(readAll(file));
            QVERIFY2(text.size() > 50, qPrintable(file + u" is nearly empty"_s));
            QVERIFY2(text.count(u'\n') >= 2, qPrintable(file + u" has no rows"_s));
            if (extension == u"csv"_s || extension == u"tsv"_s) {   // the generic writers: "# <app> - <Title>" header
                QVERIFY2(text.contains(controller->title()), qPrintable(file + u" does not name the instrument"_s));
                const QStringList lines = text.split(u'\n', Qt::SkipEmptyParts);
                const QChar separator = extension == u"csv"_s ? u',' : u'\t';
                QStringList body;
                for (const QString& line : lines)
                    if (!line.startsWith(u'#'))
                        body.append(line);
                QVERIFY2(body.size() >= 2, qPrintable(file + u": header row and one data row expected"_s));
                const qsizetype columns = body.first().split(separator).size();
                QVERIFY2(columns >= 2, qPrintable(file + u": a time or index column and one value column at least"_s));
                for (const QString& row : std::as_const(body))
                    QCOMPARE(row.split(separator).size(), columns);   // a rectangular table
            }
        }

        // --- Images and pages of the real panel.
        QSize displaySize;
        const QImage panel = grabPanel(id, &displaySize);
        QVERIFY2(!panel.isNull(), "the panel could not be rendered");
        QVERIFY2(notBlank(panel), "the rendered panel is blank");
        const QString source = path(id + u"-panel.png"_s);
        QVERIFY(panel.save(source));
        const QString title = controller->title();
        const QVariantMap metadata = controller->exportMetadata();

        // PNG, plain: the same pixels, the same size.
        const QString plain = path(id + u"-plain.png"_s);
        QVERIFY2(exporter->writeImage(QUrl::fromLocalFile(plain), source, title, metadata, {}), qPrintable(exporter->lastError()));
        const QImage plainImage(plain);
        QCOMPARE(plainImage.size(), panel.size());
        QVERIFY(notBlank(plainImage));

        // PNG with the header and the settings table: bigger than the capture, not blank.
        const QString decorated = path(id + u"-table.png"_s);
        const QVariantMap stamped{{u"settingsTable"_s, true}, {u"userName"_s, true}, {u"timeStamp"_s, true}};
        QVERIFY2(exporter->writeImage(QUrl::fromLocalFile(decorated), source, title, metadata, stamped), qPrintable(exporter->lastError()));
        const QImage decoratedImage(decorated);
        QVERIFY2(decoratedImage.height() > panel.height() && decoratedImage.width() >= panel.width(),
                 qPrintable(u"decorated %1x%2 for a %3x%4 capture"_s.arg(decoratedImage.width()).arg(decoratedImage.height())
                                .arg(panel.width()).arg(panel.height())));
        QVERIFY(notBlank(decoratedImage));

        // Ink saver: same size, light background, different pixels.
        const QString ink = path(id + u"-ink.png"_s);
        QVERIFY(exporter->writeImage(QUrl::fromLocalFile(ink), source, title, metadata, {{u"inkSaver"_s, true}}));
        const QImage inkImage(ink);
        QCOMPARE(inkImage.size(), panel.size());
        QVERIFY(inkImage != plainImage);
        QVERIFY2(inkImage.pixelColor(2, 2).lightness() > 128, "ink saver left a dark background");
        QVERIFY(notBlank(inkImage));

        // PDF: landscape and portrait A4, one page each, a real file.
        for (const bool portrait : {false, true}) {
            const QString pdf = path(id + (portrait ? u"-portrait.pdf"_s : u"-landscape.pdf"_s));
            QVariantMap options = stamped;
            options.insert(u"orientation"_s, portrait ? u"portrait"_s : u"landscape"_s);
            QVERIFY2(exporter->writePdf(QUrl::fromLocalFile(pdf), source, title, metadata, options), qPrintable(exporter->lastError()));
            QVERIFY2(QFileInfo(pdf).size() > 4000, qPrintable(pdf));
            QString why;
            const PdfInfo info = inspectPdf(pdf, &why);
            QVERIFY2(why.isEmpty(), qPrintable(pdf + u": "_s + why));
            QCOMPARE(info.pages, 1);
            QVERIFY2(qAbs(info.width - (portrait ? 595.3 : 841.9)) < 2 && qAbs(info.height - (portrait ? 841.9 : 595.3)) < 2,
                     qPrintable(u"%1: page %2 x %3 pt"_s.arg(pdf).arg(info.width).arg(info.height)));
        }

        // Print path, written to a PDF file instead of a printer (QPrinter, offscreen).
        if (exporter->printingAvailable()) {
            const QString printed = path(id + u"-printed.pdf"_s);
            QVariantMap options = stamped;
            options.insert(u"outputFile"_s, printed);
            QVERIFY2(exporter->print(source, title, metadata, options), qPrintable(exporter->lastError()));
            QVERIFY2(QFileInfo(printed).size() > 4000, qPrintable(printed));
            QString why;
            const PdfInfo info = inspectPdf(printed, &why);
            QVERIFY2(why.isEmpty(), qPrintable(printed + u": "_s + why));
            QCOMPARE(info.pages, 1);
            QVERIFY2(info.width > info.height, "printed page should be landscape by default");
        }
        QVERIFY(displaySize.isEmpty() || displaySize.width() > 100);   // the panel has a display area
    }

    void failuresAreReported()
    {
        DataExport* exporter = DataExport::instance();
        QVERIFY(!exporter->writeImage(QUrl::fromLocalFile(path(u"x.png"_s)), path(u"does-not-exist.png"_s), u"T"_s, {}, {}));
        QVERIFY(!exporter->lastError().isEmpty());
        QVERIFY(!exporter->writePdf(QUrl::fromLocalFile(path(u"x.pdf"_s)), path(u"does-not-exist.png"_s), u"T"_s, {}, {}));
        QVERIFY(!exporter->print(path(u"does-not-exist.png"_s), u"T"_s, {}, {{u"outputFile"_s, path(u"y.pdf"_s)}}));
        QVERIFY(!QFile::exists(path(u"x.png"_s)));
        QVERIFY(!QFile::exists(path(u"x.pdf"_s)));
    }
};

int main(int argc, char* argv[])
{
    QGuiApplication app(argc, argv);
    QTemporaryDir settingsFolder;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsFolder.path());
    QCoreApplication::setOrganizationName(u"MYBENCH content tests"_s);
    QCoreApplication::setApplicationName(u"content-exports"_s);
    registerBuiltInstruments(*InstrumentRegistry::instance());
    TstExports test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_exports.moc"
