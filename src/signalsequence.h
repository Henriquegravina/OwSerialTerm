// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QList>
#include <QObject>
#include <QTimer>
#include <functional>
#include <optional>

// One step: set the lines, hold a BREAK for breakMs, then wait delayMs.
struct SignalStep {
    std::optional<bool> dtr;
    std::optional<bool> rts;
    int breakMs = 0;
    int delayMs = 0;
};

// The lines being driven, and their state before the sequence.
struct SignalPins {
    std::function<bool(bool)> setDtr;
    std::function<bool(bool)> setRts;
    std::function<bool(bool)> setBreak;
    bool dtr = false;
    bool rts = false;
};

// Runs timed changes of DTR, RTS and BREAK.
class SignalSequence : public QObject
{
    Q_OBJECT
public:
    enum class Result { Done, Failed, Aborted };

    static constexpr int kMaxSteps = 32;
    static constexpr int kMaxStepMs = 5000;
    static constexpr int kMaxTotalMs = 30000;

    SignalSequence(const QList<SignalStep> &steps, SignalPins pins, QObject *parent = nullptr);

    void start();
    // Stops early. With restore, the lines go back to their previous state.
    void abort(bool restore);

signals:
    void finished(SignalSequence::Result result);

private:
    void advance();
    void restore();
    void end(Result result);

    QList<SignalStep> m_steps;
    SignalPins m_pins;
    QTimer m_timer;
    qsizetype m_next = 0;
    int m_pendingDelay = -1; // delay still due after the current BREAK
    bool m_changedDtr = false;
    bool m_changedRts = false;
    bool m_finished = false;
};
