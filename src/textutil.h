// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QByteArray>
#include <QString>

namespace textutil {

// Device bytes as plain text: ANSI sequences and control characters removed,
// CR/LF normalised to '\n', backspaces applied.
QString plainText(const QByteArray &raw);

// Length of the prefix of raw that does not end in the middle of a UTF-8
// character or an escape sequence.
qsizetype completePrefix(const QByteArray &raw);

// Makes control characters visible, e.g. "ls\r" -> "ls\\r".
QString visible(const QByteArray &data);

} // namespace textutil
