// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QByteArray>
#include <QColor>
#include <QList>

enum class Origin { User, Remote };

// Turns the raw device stream into the stream shown on screen, painting the
// bytes that were sent by the user or by a remote source (AI, scripts).
//
// DeviceEcho: characters echoed back by the device are recognised and painted.
// LocalEcho:  sent text is written to the screen by us.
//
// Colour codes are never inserted inside an escape sequence or a UTF-8
// character, and the foreground colour chosen by the device is restored.
class EchoColorizer
{
public:
    enum class Mode { DeviceEcho, LocalEcho };

    static constexpr qint64 kEchoTimeoutMs = 1500;

    void setMode(Mode mode);
    Mode mode() const { return m_mode; }
    void setColor(Origin origin, const QColor &color);
    QColor color(Origin origin) const;

    // Register sent bytes. Returns bytes to display right away (local echo).
    QByteArray sent(const QByteArray &data, Origin origin, qint64 nowMs);
    // Process bytes received from the device. Returns bytes to display.
    QByteArray received(const QByteArray &data, qint64 nowMs);
    // A line of our own on screen, in the colour of the source.
    QByteArray notice(const QByteArray &text, Origin origin);
    void reset();

private:
    enum class State { Ground, Escape, EscapeIntermediate, Csi, String, StringEscape, Utf8 };

    struct Pending {
        QByteArray ch;
        Origin origin;
        qint64 sentAt;
        int line;
        bool lineEnded = false;
        bool fresh = true; // nothing printable received since it was sent
    };

    void feed(unsigned char c, QByteArray &out, qint64 nowMs);
    void character(const QByteArray &ch, QByteArray &out, qint64 nowMs);
    void newline(qint64 nowMs);
    void expire(qint64 nowMs);
    void applySgr();
    void paint(QByteArray &out, Origin origin);
    void unpaint(QByteArray &out);
    QByteArray localEcho(const QByteArray &data, Origin origin);

    Mode m_mode = Mode::DeviceEcho;
    QColor m_userColor{0x3d, 0x9b, 0xff};
    QColor m_remoteColor{0xff, 0x4f, 0x4f};
    QList<Pending> m_pending;
    qint64 m_lastMatchAt = 0;
    int m_line = 0;

    State m_state = State::Ground;
    QByteArray m_utf8;
    int m_utf8Need = 0;
    QByteArray m_csi;
    QByteArray m_deviceFg = "39";
    QByteArray m_savedFg = "39";
    int m_painted = -1; // origin currently painted, -1 for none
    QByteArray m_deferredLocal;
};
