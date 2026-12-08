// SPDX-License-Identifier: GPL-2.0-or-later
#include "i18n.h"

#include <QCoreApplication>
#include <QDir>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>
#include <QTranslator>

namespace i18n {
namespace {
const QString kPrefix = QStringLiteral("owserialterm_");

// The same settings file for the window and for owsterm.
QSettings settings()
{
    return QSettings(QStringLiteral("OwSerialTerm"), QStringLiteral("OwSerialTerm"));
}
} // namespace

QStringList availableLanguages()
{
    QStringList codes{QStringLiteral("en")};
    const QStringList files = QDir(QStringLiteral(":/i18n")).entryList({kPrefix + QStringLiteral("*.qm")});
    for (const QString &file : files)
        codes << file.mid(kPrefix.size()).chopped(3);
    return codes;
}

QString displayName(const QString &code)
{
    if (code == QLatin1String("en"))
        return QStringLiteral("English");
    const QLocale locale(code);
    QString name = locale.nativeLanguageName();
    if (name.isEmpty())
        return code;
    name[0] = name[0].toUpper();
    // Name the country when the code does, as in pt_BR.
    if (code.contains(QLatin1Char('_'))) {
        name = name.section(QStringLiteral(" ("), 0, 0);
        name += QStringLiteral(" (%1)").arg(locale.nativeTerritoryName());
    }
    return name;
}

QString savedLanguage()
{
    return settings().value(QStringLiteral("language")).toString();
}

void saveLanguage(const QString &code)
{
    settings().setValue(QStringLiteral("language"), code);
}

void install(QCoreApplication &app)
{
    QString code = qEnvironmentVariable("OWSERIAL_LANG");
    if (code.isEmpty())
        code = savedLanguage();
    const QLocale locale = code.isEmpty() ? QLocale::system() : QLocale(code);

    auto *own = new QTranslator(&app);
    if (!own->load(locale, QStringLiteral("owserialterm"), QStringLiteral("_"), QStringLiteral(":/i18n"))) {
        delete own; // English
        return;
    }
    // Qt's own texts (standard dialogs and buttons) in the same language.
    auto *qt = new QTranslator(&app);
    if (qt->load(QLocale(own->language()), QStringLiteral("qtbase"), QStringLiteral("_"),
                 QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        app.installTranslator(qt);
    else
        delete qt;
    app.installTranslator(own);
}

} // namespace i18n
