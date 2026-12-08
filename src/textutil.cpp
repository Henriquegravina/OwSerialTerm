// SPDX-License-Identifier: GPL-2.0-or-later
#include "textutil.h"

#include <QStringDecoder>

namespace textutil {
namespace {

// Returns the index just past the escape sequence starting at raw[i] == ESC,
// or -1 if the sequence is not complete yet.
qsizetype skipEscape(const QByteArray &raw, qsizetype i)
{
    const qsizetype n = raw.size();
    if (++i >= n)
        return -1;
    const unsigned char kind = raw[i];
    if (kind == '[') {
        for (++i; i < n; ++i) {
            const unsigned char c = raw[i];
            if (c >= 0x40 && c <= 0x7e)
                return i + 1;
        }
        return -1;
    }
    if (kind == ']' || kind == 'P' || kind == '_' || kind == '^' || kind == 'X') {
        for (++i; i < n; ++i) {
            if (raw[i] == '\a')
                return i + 1;
            if (raw[i] == '\x1b')
                return i + 1 < n ? i + 2 : -1;
        }
        return -1;
    }
    while (i < n && static_cast<unsigned char>(raw[i]) >= 0x20 && static_cast<unsigned char>(raw[i]) <= 0x2f)
        ++i;
    return i < n ? i + 1 : -1;
}

} // namespace

QString plainText(const QByteArray &raw)
{
    QByteArray out;
    out.reserve(raw.size());
    qsizetype lineStart = 0;
    for (qsizetype i = 0; i < raw.size();) {
        const unsigned char c = raw[i];
        if (c == 0x1b) {
            const qsizetype next = skipEscape(raw, i);
            if (next < 0)
                break;
            i = next;
            continue;
        }
        if (c == '\n') {
            out += '\n';
            lineStart = out.size();
        } else if (c == '\r') {
            // A lone CR is treated as a line break so progress output stays readable.
            qsizetype j = i + 1;
            while (j < raw.size() && raw[j] == '\r')
                ++j;
            if (j < raw.size() && raw[j] != '\n') {
                out += '\n';
                lineStart = out.size();
            }
        } else if (c == '\b') {
            if (out.size() > lineStart) {
                // Remove one whole UTF-8 character.
                qsizetype end = out.size() - 1;
                while (end > lineStart && (static_cast<unsigned char>(out[end]) & 0xc0) == 0x80)
                    --end;
                out.truncate(end);
            }
        } else if (c == '\t' || (c >= 0x20 && c != 0x7f)) {
            out += static_cast<char>(c);
        }
        ++i;
    }
    return QString::fromUtf8(out);
}

qsizetype completePrefix(const QByteArray &raw)
{
    qsizetype end = raw.size();
    const qsizetype esc = raw.lastIndexOf('\x1b');
    // Ignore very old unterminated sequences so that a stray ESC cannot stall readers.
    if (esc >= 0 && end - esc < 64 && skipEscape(raw, esc) < 0)
        return esc;
    for (qsizetype back = 1; back <= 3 && back <= end; ++back) {
        const unsigned char c = raw[end - back];
        if ((c & 0xc0) == 0x80)
            continue;
        const int need = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
        if (need > back)
            end -= back;
        break;
    }
    return end;
}

QString visible(const QByteArray &data)
{
    // Binary data is shown in hexadecimal so that no byte is hidden.
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString text = decoder(data);
    if (decoder.hasError())
        return QStringLiteral("hex: ") + QString::fromLatin1(data.toHex(' '));

    QString out;
    for (const QChar ch : text) {
        const ushort u = ch.unicode();
        if (ch == u'\r')
            out += QStringLiteral("\\r");
        else if (ch == u'\n')
            out += QStringLiteral("\\n");
        else if (ch == u'\t')
            out += QStringLiteral("\\t");
        else if (u < 0x20 || (u >= 0x7f && u < 0xa0) || ch.category() == QChar::Other_Format)
            out += QStringLiteral("\\x%1").arg(u, 2, 16, QLatin1Char('0'));
        else
            out += ch;
    }
    return out;
}

} // namespace textutil
