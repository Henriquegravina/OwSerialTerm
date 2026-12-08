// SPDX-License-Identifier: GPL-2.0-or-later
#include "signalsequence.h"

SignalSequence::SignalSequence(const QList<SignalStep> &steps, SignalPins pins, QObject *parent)
    : QObject(parent), m_steps(steps), m_pins(std::move(pins))
{
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &SignalSequence::advance);
}

void SignalSequence::start()
{
    advance();
}

// Runs steps until one of them needs to wait.
void SignalSequence::advance()
{
    if (m_finished)
        return;
    if (m_pendingDelay >= 0) { // a BREAK has just been held long enough
        const int delay = std::exchange(m_pendingDelay, -1);
        if (!m_pins.setBreak(false)) {
            restore();
            return end(Result::Failed);
        }
        if (delay > 0)
            return m_timer.start(delay);
    }
    while (m_next < m_steps.size()) {
        const SignalStep step = m_steps.at(m_next++);
        bool ok = true;
        if (step.dtr) {
            ok = m_pins.setDtr(*step.dtr);
            m_changedDtr = m_changedDtr || ok;
        }
        if (ok && step.rts) {
            ok = m_pins.setRts(*step.rts);
            m_changedRts = m_changedRts || ok;
        }
        if (ok && step.breakMs > 0) {
            ok = m_pins.setBreak(true);
            if (ok) {
                m_pendingDelay = step.delayMs;
                return m_timer.start(step.breakMs);
            }
        }
        if (!ok) {
            restore();
            return end(Result::Failed);
        }
        if (step.delayMs > 0)
            return m_timer.start(step.delayMs);
    }
    end(Result::Done);
}

void SignalSequence::abort(bool restoreLines)
{
    if (m_finished)
        return;
    if (restoreLines)
        restore();
    end(Result::Aborted);
}

void SignalSequence::restore()
{
    if (m_pendingDelay >= 0) {
        m_pendingDelay = -1;
        m_pins.setBreak(false);
    }
    if (m_changedDtr)
        m_pins.setDtr(m_pins.dtr);
    if (m_changedRts)
        m_pins.setRts(m_pins.rts);
}

void SignalSequence::end(Result result)
{
    m_finished = true;
    m_timer.stop();
    emit finished(result);
}
