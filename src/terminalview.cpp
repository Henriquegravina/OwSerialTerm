// SPDX-License-Identifier: GPL-2.0-or-later
#include "terminalview.h"

#include <QSocketNotifier>
#include <cerrno>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

namespace {
constexpr qsizetype kMaxQueue = 8 * 1024 * 1024;
}

TerminalView::TerminalView(QWidget *parent) : QTermWidget(0, parent)
{
    startTerminalTeletype();
    setTerminalSizeHint(false);
    setFlowControlEnabled(false);
    setFlowControlWarningEnabled(false);
    setHistorySize(10000);
    setScrollBarPosition(QTermWidgetInterface::ScrollBarRight);

    // The widget reads from the master side of this pty; we write to the slave.
    m_fd = getPtySlaveFd();
    termios tio{};
    if (tcgetattr(m_fd, &tio) == 0) {
        cfmakeraw(&tio);
        tcsetattr(m_fd, TCSANOW, &tio);
    }
    // Non-blocking: the reader runs in this same thread.
    fcntl(m_fd, F_SETFL, fcntl(m_fd, F_GETFL) | O_NONBLOCK);
    m_writable = new QSocketNotifier(m_fd, QSocketNotifier::Write, this);
    m_writable->setEnabled(false);
    connect(m_writable, &QSocketNotifier::activated, this, &TerminalView::flush);
}

void TerminalView::display(const QByteArray &data)
{
    if (data.isEmpty() || m_queue.size() > kMaxQueue)
        return;
    m_queue += data;
    flush();
}

void TerminalView::flush()
{
    while (!m_queue.isEmpty()) {
        const ssize_t n = ::write(m_fd, m_queue.constData(), m_queue.size());
        if (n > 0) {
            m_queue.remove(0, n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            if (n < 0 && errno != EAGAIN)
                m_queue.clear();
            break;
        }
    }
    m_writable->setEnabled(!m_queue.isEmpty());
}
