// Help coverage: every registered instrument (and every view of one) has a help page, every page is
// embedded, has a title and links only to pages and headings that exist, and every help topic
// named in the shell's sources exists. Pages are docs/help/<id>.md, compiled in as :/mybench/help.
#include <mybench/devicehub.h>
#include <mybench/help.h>
#include <mybench/instrumentcontroller.h>
#include <mybench/instrumentregistry.h>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using mybench::Help;
using mybench::InstrumentRegistry;

void registerBuiltInstruments(mybench::InstrumentRegistry& registry);   // generated, as in the app

namespace {

QString slug(QString heading)
{
    heading = heading.trimmed().toLower();
    heading.remove(QRegularExpression(u"[^\\p{L}\\p{N} _-]"_s));
    return heading.replace(u' ', u'-');
}

QSet<QString> anchors(const QString& markdown)
{
    QSet<QString> set;
    static const QRegularExpression heading(u"^#{1,6}\\s+(.+?)\\s*$"_s, QRegularExpression::MultilineOption);
    for (auto it = heading.globalMatch(markdown); it.hasNext();)
        set.insert(slug(it.next().captured(1)));
    return set;
}

}  // namespace

class TstHelp : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        mybench::InstrumentController::setRestoreSavedSettings(false);
        QVERIFY2(!InstrumentRegistry::instance()->ids().isEmpty(), "no instrument registered");
    }

    void everyInstrumentHasAPage()
    {
        Help* help = Help::instance();
        const auto descriptors = InstrumentRegistry::instance()->descriptors();
        QVERIFY(descriptors.size() >= 9);
        for (const auto& d : descriptors) {
            QVERIFY2(help->has(d.helpId), qPrintable(u"instrument '%1' has no help page '%2'"_s.arg(d.id, d.helpId)));
            QVERIFY2(!help->markdown(d.helpId).trimmed().isEmpty(), qPrintable(d.helpId));
            QVERIFY2(help->title(d.helpId) != d.helpId, qPrintable(u"help page '%1' has no \"# title\""_s.arg(d.helpId)));
            QVERIFY2(!help->html(d.helpId, {}).isEmpty(), qPrintable(d.helpId));
            for (const QVariant& view : InstrumentRegistry::instance()->info(d.id).value(u"views"_s).toList()) {
                const QString viewHelp = view.toMap().value(u"helpId"_s, d.helpId).toString();
                QVERIFY2(help->has(viewHelp), qPrintable(u"view of '%1' has no help page '%2'"_s.arg(d.id, viewHelp)));
            }
        }
    }

    void topicsAreTheEmbeddedPages()
    {
        // Every docs/help/*.md is compiled in (the resource list is a glob made at configure time).
        QStringList sources = QDir(QStringLiteral(MYBENCH_SOURCE_DIR "/docs/help")).entryList({u"*.md"_s}, QDir::Files, QDir::Name);
        QVERIFY(!sources.isEmpty());
        QStringList embedded;
        for (const QVariant& topic : Help::instance()->topics())
            embedded.append(topic.toMap().value(u"id"_s).toString() + u".md"_s);
        embedded.sort();
        QCOMPARE(embedded, sources);
        // The pages the shell opens by name.
        for (const QString& id : {u"app"_s, u"device"_s})
            QVERIFY2(Help::instance()->has(id), qPrintable(id));
    }

    void everyLinkResolves()
    {
        Help* help = Help::instance();
        static const QRegularExpression link(u"!?\\[[^\\]]*\\]\\(([^)\\s]+)[^)]*\\)"_s);
        int checked = 0;
        for (const QVariant& topic : help->topics()) {
            const QString id = topic.toMap().value(u"id"_s).toString();
            const QString text = help->markdown(id);
            for (auto it = link.globalMatch(text); it.hasNext();) {
                const QString target = it.next().captured(1);
                const QString where = u"help page '%1' links to '%2'"_s.arg(id, target);
                if (target.startsWith(u"https://"_s))
                    continue;   // external: never fetched (no network in tests)
                QVERIFY2(!target.contains(u"://"_s) && !target.startsWith(u"mailto:"_s), qPrintable(where + u": unexpected scheme"_s));
                ++checked;
                const QString path = target.section(u'#', 0, 0);
                const QString fragment = target.section(u'#', 1);
                QString linked = id;
                if (!path.isEmpty()) {
                    linked = help->topicForLink(path);
                    QVERIFY2(!linked.isEmpty(), qPrintable(where + u": no such page"_s));
                }
                if (!fragment.isEmpty())
                    QVERIFY2(anchors(help->markdown(linked)).contains(fragment.toLower()),
                             qPrintable(where + u": no such heading"_s));
            }
        }
        QVERIFY2(checked >= 10, "the link scan found almost no links: is the pattern broken?");
    }

    void topicsNamedInTheSourcesExist()
    {
        // Help.show("x"), showHelp("x"), helpTopic: "x", .helpId = u"x"_s in the shell and the instruments.
        static const QRegularExpression named(
            u"(?:Help\\.show|showHelp)\\(\\s*\"([a-z0-9_-]+)\"|helpTopic\\s*[:=]\\s*\"([a-z0-9_-]+)\"|helpId\\s*=\\s*u\"([a-z0-9_-]+)\""_s);
        int found = 0;
        for (const QString& dir : {u"app"_s, u"ui"_s, u"instruments"_s}) {
            QDirIterator files(QStringLiteral(MYBENCH_SOURCE_DIR "/") + dir, {u"*.qml"_s, u"*.cpp"_s},
                               QDir::Files, QDirIterator::Subdirectories);
            while (files.hasNext()) {
                const QString path = files.next();
                if (path.contains(u"/tests/"_s))
                    continue;
                QFile file(path);
                QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
                const QString text = QString::fromUtf8(file.readAll());
                for (auto it = named.globalMatch(text); it.hasNext();) {
                    const auto m = it.next();
                    const QString id = m.captured(1) + m.captured(2) + m.captured(3);
                    ++found;
                    QVERIFY2(Help::instance()->has(id), qPrintable(u"%1 names help page '%2', which does not exist"_s.arg(path, id)));
                }
            }
        }
        QVERIFY2(found >= 3, "no help topic found in the sources: is the pattern broken?");
    }
};

int main(int argc, char* argv[])
{
    QGuiApplication app(argc, argv);
    QTemporaryDir settingsFolder;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsFolder.path());
    QCoreApplication::setOrganizationName(u"MYBENCH content tests"_s);
    QCoreApplication::setApplicationName(u"content-help"_s);
    registerBuiltInstruments(*InstrumentRegistry::instance());
    TstHelp test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_help.moc"
