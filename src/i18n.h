// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QString>
#include <QStringList>

class QCoreApplication;

// Interface language. English is built into the sources; every file
// translations/owserialterm_<code>.ts adds one more language.
namespace i18n {

// Language codes available, "en" first.
QStringList availableLanguages();
// Name of a language written in that language, e.g. "Português (Brasil)".
QString displayName(const QString &code);
// The user's choice; empty means "follow the system".
QString savedLanguage();
void saveLanguage(const QString &code);
// Loads translations: OWSERIAL_LANG, else the saved choice, else the system.
void install(QCoreApplication &app);

} // namespace i18n
