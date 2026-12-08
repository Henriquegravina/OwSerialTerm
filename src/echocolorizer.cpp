// SPDX-License-Identifier: GPL-2.0-or-later
#include "echocolorizer.h"

#include <algorithm>

namespace {
constexpr qsizetype kMaxPending = 65536;

int utf8Length(unsigned char lead)
{
    if (lead >= 0xc2 && lead <= 0xdf)
        return 2;
    if (lead >= 0xe0 && lead <= 0xef)
        return 3;
    if (lead >= 0xf0 && lead <= 0xf4)
        return 4;
    return 1;
}

// Splits sent data into printable characters and line endings, dropping other
// control characters and escape sequences (arrow keys, terminal replies).
// Calls onChar(ch), onEnter() and onErase().
template <typename Char, typename Enter, typename Erase>
void scanSent(const QByteArray &data, Char onChar, Enter onEnter, Erase onErase)
{
    const qsizetype n = data.size();
    for (qsizetype i = 0; i < n;) {
        const unsigned char c = data[i];
        if (c == 0x1b) {
            ++i;
            if (i < n && (data[i] == '[' || data[i] == 'O')) {
                for (++i; i < n; ++i) {
                    const unsigned char f = data[i];
                    if (f >= 0x40 && f <= 0x7e)
                        break;
                }
            }
            ++i;
        } else if (c == '\r' || c == '\n') {
            i += (c == '\r' && i + 1 < n && data[i + 1] == '\n') ? 2 : 1;
            onEnter();
        } else if (c == '\b' || c == 0x7f) {
            ++i;
            onErase();
        } else if (c < 0x20) {
            ++i;
        } else {
            const int len = utf8Length(c);
            onChar(data.mid(i, len));
            i += len;
        }
    }
}
} // namespace

void EchoColorizer::setMode(Mode mode)
{
    m_mode = mode;
    m_pending.clear();
    m_deferredLocal.clear();
}

void EchoColorizer::setColor(Origin origin, const QColor &color)
{
    (origin == Origin::User ? m_userColor : m_remoteColor) = color;
}

QColor EchoColorizer::color(Origin origin) const
{
    return origin == Origin::User ? m_userColor : m_remoteColor;
}

void EchoColorizer::reset()
{
    m_pending.clear();
    m_deferredLocal.clear();
    m_state = State::Ground;
    m_utf8.clear();
    m_csi.clear();
    m_deviceFg = m_savedFg = "39";
    m_painted = -1;
}

QByteArray EchoColorizer::sent(const QByteArray &data, Origin origin, qint64 nowMs)
{
    if (m_mode == Mode::LocalEcho) {
        const QByteArray echo = localEcho(data, origin);
        if (m_state == State::Ground)
            return echo;
        m_deferredLocal += echo;
        return {};
    }

    expire(nowMs);
    scanSent(
        data,
        [&](const QByteArray &ch) {
            if (m_pending.size() < kMaxPending)
                m_pending.append({ch, origin, nowMs, m_line});
        },
        [&] {
            for (Pending &p : m_pending)
                if (p.line == m_line)
                    p.lineEnded = true;
            ++m_line;
        },
        [&] {
            if (!m_pending.isEmpty() && m_pending.last().line == m_line)
                m_pending.removeLast();
        });
    return {};
}

QByteArray EchoColorizer::notice(const QByteArray &text, Origin origin)
{
    QByteArray line;
    paint(line, origin);
    line += text;
    unpaint(line);
    line = "\r\n" + line + "\r\n";
    if (m_state == State::Ground)
        return line;
    m_deferredLocal += line;
    return {};
}

QByteArray EchoColorizer::localEcho(const QByteArray &data, Origin origin)
{
    QByteArray out;
    scanSent(
        data,
        [&](const QByteArray &ch) {
            paint(out, origin);
            out += ch;
        },
        [&] {
            unpaint(out);
            out += "\r\n";
        },
        [&] {
            unpaint(out);
            out += "\b \b";
        });
    unpaint(out);
    return out;
}

QByteArray EchoColorizer::received(const QByteArray &data, qint64 nowMs)
{
    QByteArray out;
    out.reserve(data.size() + 64);
    expire(nowMs);
    for (const char c : data) {
        feed(static_cast<unsigned char>(c), out, nowMs);
        if (m_state == State::Ground && !m_deferredLocal.isEmpty()) {
            unpaint(out);
            out += m_deferredLocal;
            m_deferredLocal.clear();
        }
    }
    unpaint(out);
    return out;
}

void EchoColorizer::feed(unsigned char c, QByteArray &out, qint64 nowMs)
{
    const char ch = static_cast<char>(c);

    // CAN and SUB abort any sequence.
    if ((c == 0x18 || c == 0x1a) && m_state != State::Ground && m_state != State::Utf8) {
        m_state = State::Ground;
        out += ch;
        return;
    }

    switch (m_state) {
    case State::Utf8:
        if ((c & 0xc0) == 0x80) {
            m_utf8 += ch;
            if (m_utf8.size() == m_utf8Need) {
                m_state = State::Ground;
                character(m_utf8, out, nowMs);
            }
            return;
        }
        // Broken character: pass it through and handle the current byte normally.
        unpaint(out);
        out += m_utf8;
        m_state = State::Ground;
        [[fallthrough]];
    case State::Ground:
        if (c == 0x1b) {
            unpaint(out);
            out += ch;
            m_state = State::Escape;
        } else if (c < 0x20 || c == 0x7f) {
            unpaint(out);
            out += ch;
            if (c == '\n')
                newline(nowMs);
        } else if (utf8Length(c) > 1) {
            m_utf8 = QByteArray(1, ch);
            m_utf8Need = utf8Length(c);
            m_state = State::Utf8;
        } else {
            character(QByteArray(1, ch), out, nowMs);
        }
        return;
    case State::Escape:
        out += ch;
        if (c == '[') {
            m_csi.clear();
            m_state = State::Csi;
        } else if (c == ']' || c == 'P' || c == '_' || c == '^' || c == 'X') {
            m_state = State::String;
        } else if (c >= 0x20 && c <= 0x2f) {
            m_state = State::EscapeIntermediate;
        } else if (c >= 0x30) {
            if (c == 'c')
                m_deviceFg = m_savedFg = "39";
            else if (c == '7')
                m_savedFg = m_deviceFg;
            else if (c == '8')
                m_deviceFg = m_savedFg;
            m_state = State::Ground;
        }
        return;
    case State::EscapeIntermediate:
        out += ch;
        if (c >= 0x30)
            m_state = State::Ground;
        return;
    case State::Csi:
        out += ch;
        if (c >= 0x40 && c <= 0x7e) {
            if (c == 'm')
                applySgr();
            m_state = State::Ground;
        } else if (c == 0x1b) {
            m_state = State::Escape;
        } else if (c >= 0x20 && m_csi.size() < 128) {
            m_csi += ch;
        }
        return;
    case State::String:
        out += ch;
        if (c == '\a')
            m_state = State::Ground;
        else if (c == 0x1b)
            m_state = State::StringEscape;
        return;
    case State::StringEscape:
        out += ch;
        m_state = c == '\\' ? State::Ground : State::String;
        return;
    }
}

void EchoColorizer::character(const QByteArray &ch, QByteArray &out, qint64 nowMs)
{
    const bool match = !m_pending.isEmpty() && m_pending.first().ch == ch;
    if (match) {
        paint(out, m_pending.first().origin);
        m_pending.removeFirst();
        m_lastMatchAt = nowMs;
    } else {
        unpaint(out);
    }
    out += ch;
    for (Pending &p : m_pending)
        p.fresh = false;
}

// A line was sent and the first thing to come back is a line break: the device
// does not echo it (a password, for instance). Stop waiting for it, so that
// later output is not painted by mistake.
void EchoColorizer::newline(qint64)
{
    if (m_pending.isEmpty() || !m_pending.first().fresh || !m_pending.first().lineEnded)
        return;
    const int line = m_pending.first().line;
    while (!m_pending.isEmpty() && m_pending.first().line == line)
        m_pending.removeFirst();
}

void EchoColorizer::expire(qint64 nowMs)
{
    while (!m_pending.isEmpty()
           && nowMs - std::max(m_pending.first().sentAt, m_lastMatchAt) > kEchoTimeoutMs)
        m_pending.removeFirst();
}

// Track the foreground colour selected by the device.
void EchoColorizer::applySgr()
{
    if (!m_csi.isEmpty() && (m_csi[0] < '0' || m_csi[0] > ';'))
        return; // private sequence
    const QList<QByteArray> p = m_csi.split(';');
    for (qsizetype i = 0; i < p.size(); ++i) {
        if (p[i].startsWith("38:")) {
            m_deviceFg = p[i];
            continue;
        }
        const int v = p[i].toInt();
        if (v == 0 || v == 39) {
            m_deviceFg = "39";
        } else if ((v >= 30 && v <= 37) || (v >= 90 && v <= 97)) {
            m_deviceFg = p[i];
        } else if ((v == 38 || v == 48) && i + 1 < p.size()) {
            const int extra = p[i + 1].toInt() == 2 ? 4 : 2;
            if (v == 38 && i + extra < p.size())
                m_deviceFg = p.mid(i, extra + 1).join(';');
            i += extra;
        }
    }
}

void EchoColorizer::paint(QByteArray &out, Origin origin)
{
    if (m_painted == static_cast<int>(origin))
        return;
    const QColor c = color(origin);
    out += "\x1b[38;2;" + QByteArray::number(c.red()) + ';' + QByteArray::number(c.green()) + ';'
        + QByteArray::number(c.blue()) + 'm';
    m_painted = static_cast<int>(origin);
}

void EchoColorizer::unpaint(QByteArray &out)
{
    if (m_painted < 0)
        return;
    out += "\x1b[" + m_deviceFg + 'm';
    m_painted = -1;
}
