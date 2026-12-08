// SPDX-License-Identifier: GPL-2.0-or-later
#include "echocolorizer.h"
#include "textutil.h"

#include <QTest>

namespace {
const QByteArray BLUE = "\x1b[38;2;61;155;255m";
const QByteArray RED = "\x1b[38;2;255;79;79m";
const QByteArray OFF = "\x1b[39m";
}

class TestColorizer : public QObject
{
    Q_OBJECT
private slots:
    void paintsDeviceEcho()
    {
        EchoColorizer c;
        QVERIFY(c.sent("ls\r", Origin::User, 0).isEmpty());
        QCOMPARE(c.received("ls\r\nfile\r\n", 10), BLUE + "ls" + OFF + "\r\nfile\r\n");
    }
    void paintsEachOrigin()
    {
        EchoColorizer c;
        c.sent("a", Origin::User, 0);
        c.sent("b", Origin::Remote, 0);
        QCOMPARE(c.received("ab", 1), BLUE + "a" + RED + "b" + OFF);
    }
    void echoSplitAcrossReads()
    {
        EchoColorizer c;
        c.sent("hi\r", Origin::Remote, 0);
        QCOMPARE(c.received("h", 1), RED + "h" + OFF);
        QCOMPARE(c.received("i\r\n", 2), RED + "i" + OFF + "\r\n");
    }
    void restoresDeviceColour()
    {
        EchoColorizer c;
        c.sent("x", Origin::User, 0);
        QCOMPARE(c.received("\x1b[1;32m> x!", 1), "\x1b[1;32m> " + BLUE + "x\x1b[32m!");
        c.sent("y", Origin::User, 2);
        QCOMPARE(c.received("\x1b[38;5;208;48;5;17my", 3),
                 "\x1b[38;5;208;48;5;17m" + BLUE + "y\x1b[38;5;208m");
    }
    void neverBreaksSequences()
    {
        EchoColorizer c;
        c.sent("m", Origin::User, 0);
        // The 'm' ending the sequence is not an echo, even split across reads.
        QCOMPARE(c.received("\x1b[3", 1), QByteArray("\x1b[3"));
        QCOMPARE(c.received("1mm", 2), "1m" + BLUE + "m\x1b[31m");
    }
    void keepsUtf8Whole()
    {
        EchoColorizer c;
        c.sent("é", Origin::User, 0);
        const QByteArray e = "é";
        QVERIFY(c.received(e.left(1), 1).isEmpty());
        QCOMPARE(c.received(e.mid(1), 2), BLUE + e + OFF);
    }
    void passwordIsNotMatchedLater()
    {
        EchoColorizer c;
        for (const char *key : {"a", "b", "c", "\r"})
            c.sent(key, Origin::User, 0);
        QCOMPARE(c.received("\r\nabc ok", 5), QByteArray("\r\nabc ok"));
    }
    void multiLinePasteStaysPainted()
    {
        EchoColorizer c;
        c.sent("a\rb\r", Origin::User, 0);
        QCOMPARE(c.received("a\r\nout\r\nb\r\n", 5), BLUE + "a" + OFF + "\r\nout\r\n" + BLUE + "b" + OFF + "\r\n");
    }
    void unansweredKeyExpires()
    {
        EchoColorizer c;
        c.sent("q", Origin::User, 0);
        c.sent("z", Origin::User, 5000);
        QCOMPARE(c.received("z", 5001), BLUE + "z" + OFF);
        c.sent("k", Origin::User, 6000);
        QCOMPARE(c.received("k", 9000), QByteArray("k"));
    }
    void arrowKeysAreNotExpected()
    {
        EchoColorizer c;
        c.sent("\x1b[A", Origin::User, 0);
        QCOMPARE(c.received("A", 1), QByteArray("A"));
    }
    void localEcho()
    {
        EchoColorizer c;
        c.setMode(EchoColorizer::Mode::LocalEcho);
        QCOMPARE(c.sent("go\r", Origin::Remote, 0), RED + "go" + OFF + "\r\n");
        QCOMPARE(c.received("go", 1), QByteArray("go"));
    }
    void localEchoWaitsForSequenceEnd()
    {
        EchoColorizer c;
        c.setMode(EchoColorizer::Mode::LocalEcho);
        c.received("\x1b[", 0);
        QVERIFY(c.sent("a", Origin::User, 1).isEmpty());
        QCOMPARE(c.received("2J", 2), "2" + QByteArray("J") + BLUE + "a" + OFF);
    }
    void visibleHidesNothing()
    {
        QCOMPARE(textutil::visible("ls\r\x03"), QString("ls\\r\\x03"));
        QCOMPARE(textutil::visible("\xff\x01"), QString("hex: ff 01"));
    }
    void plainText()
    {
        QCOMPARE(textutil::plainText("\x1b[31mred\x1b[0m\r\nab\bc\r\n\x1b]0;t\a$ "), QString("red\nac\n$ "));
        QCOMPARE(textutil::completePrefix("ok\x1b[3"), 2);
        QCOMPARE(textutil::completePrefix("ok\xc3"), 2);
        QCOMPARE(textutil::completePrefix("ok é"), qsizetype(QByteArray("ok é").size()));
    }
};

QTEST_APPLESS_MAIN(TestColorizer)
#include "test_colorizer.moc"
