// SPDX-License-Identifier: GPL-2.0-or-later
#include "signalsequence.h"

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>

using Result = SignalSequence::Result;

class TestSignalSequence : public QObject
{
    Q_OBJECT

    QStringList m_log;
    QList<qint64> m_at;
    QElapsedTimer m_clock;
    QString m_failOn;

    SignalPins pins()
    {
        auto pin = [this](const QString &name) {
            return [this, name](bool on) {
                const QString entry = name + (on ? "1" : "0");
                if (entry == m_failOn)
                    return false;
                m_log << entry;
                m_at << m_clock.elapsed();
                return true;
            };
        };
        return {pin("D"), pin("R"), pin("B"), true, true};
    }

private slots:
    void init()
    {
        m_log.clear();
        m_at.clear();
        m_failOn.clear();
        m_clock.start();
    }
    void runsStepsInOrderWithDelays()
    {
        SignalSequence s({{false, true, 0, 60}, {true, false, 0, 40}, {{}, true, 0, 0}}, pins());
        QSignalSpy done(&s, &SignalSequence::finished);
        s.start();
        QCOMPARE(m_log, QStringList({"D0", "R1"}));
        QTRY_COMPARE(done.size(), 1);
        QCOMPARE(done[0][0].value<Result>(), Result::Done);
        QCOMPARE(m_log, QStringList({"D0", "R1", "D1", "R0", "R1"}));
        QVERIFY(m_at[2] - m_at[0] >= 60);
        QVERIFY(m_at[4] - m_at[2] >= 40);
    }
    void holdsBreakThenWaits()
    {
        SignalSequence s({{{}, {}, 50, 30}, {false, {}, 0, 0}}, pins());
        QSignalSpy done(&s, &SignalSequence::finished);
        s.start();
        QTRY_COMPARE(done.size(), 1);
        QCOMPARE(m_log, QStringList({"B1", "B0", "D0"}));
        QVERIFY(m_at[1] - m_at[0] >= 50);
        QVERIFY(m_at[2] - m_at[1] >= 30);
    }
    void failureRestoresChangedLines()
    {
        m_failOn = "R0";
        SignalSequence s({{false, {}, 0, 0}, {{}, false, 0, 0}, {true, {}, 0, 0}}, pins());
        QSignalSpy done(&s, &SignalSequence::finished);
        s.start();
        QCOMPARE(done.size(), 1);
        QCOMPARE(done[0][0].value<Result>(), Result::Failed);
        QCOMPARE(m_log, QStringList({"D0", "D1"}));
    }
    void abortRestoresAndStops()
    {
        SignalSequence s({{false, false, 100, 0}, {true, true, 0, 0}}, pins());
        QSignalSpy done(&s, &SignalSequence::finished);
        s.start();
        s.abort(true);
        QTest::qWait(150);
        QCOMPARE(done.size(), 1);
        QCOMPARE(done[0][0].value<Result>(), Result::Aborted);
        QCOMPARE(m_log, QStringList({"D0", "R0", "B1", "B0", "D1", "R1"}));
    }
};

QTEST_GUILESS_MAIN(TestSignalSequence)
#include "test_signalsequence.moc"
