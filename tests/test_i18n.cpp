// SPDX-License-Identifier: GPL-2.0-or-later
#include "i18n.h"

#include <QCoreApplication>
#include <QFile>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>
#include <QXmlStreamReader>

class TestI18n : public QObject
{
    Q_OBJECT

    static QStringList placeholders(const QString &text)
    {
        static const QRegularExpression re(QStringLiteral("%\\d|\\{OWSTERM\\}"));
        QStringList found;
        for (auto it = re.globalMatch(text); it.hasNext();)
            found << it.next().captured();
        found.sort();
        return found;
    }

private slots:
    void translationsAreComplete_data()
    {
        QTest::addColumn<QString>("path");
        const QDir dir(TRANSLATIONS_DIR);
        for (const QString &file : dir.entryList({"*.ts"}))
            QTest::newRow(qPrintable(file)) << dir.filePath(file);
    }
    void translationsAreComplete()
    {
        QFETCH(QString, path);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QXmlStreamReader xml(&file);
        QString source;
        int messages = 0;
        while (!xml.atEnd()) {
            if (xml.readNext() != QXmlStreamReader::StartElement)
                continue;
            if (xml.name() == u"source") {
                source = xml.readElementText();
            } else if (xml.name() == u"translation") {
                QVERIFY2(xml.attributes().value("type") != u"unfinished", qPrintable(source));
                const QString text = xml.readElementText();
                QVERIFY2(!text.isEmpty(), qPrintable(source));
                QCOMPARE(placeholders(text), placeholders(source));
                ++messages;
            }
        }
        QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
        QVERIFY(messages > 0);
    }
    void listsLanguages()
    {
        QVERIFY(i18n::availableLanguages().contains("en"));
        QVERIFY(i18n::availableLanguages().contains("pt_BR"));
        QCOMPARE(i18n::displayName("pt_BR"), QString("Português (Brasil)"));
    }
    void remembersChoiceAndTranslates()
    {
        QCOMPARE(QCoreApplication::translate("MainWindow", "Connect"), QString("Connect"));
        i18n::saveLanguage("pt_BR");
        QCOMPARE(i18n::savedLanguage(), QString("pt_BR"));
        i18n::install(*qApp);
        QCOMPARE(QCoreApplication::translate("MainWindow", "Connect"), QString("Conectar"));
    }
};

int main(int argc, char **argv)
{
    QTemporaryDir config;
    qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
    qunsetenv("OWSERIAL_LANG");
    QCoreApplication app(argc, argv);
    TestI18n test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_i18n.moc"
