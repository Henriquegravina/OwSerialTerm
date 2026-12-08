// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QByteArray>
#include <qtermwidget.h>

class QSocketNotifier;

// QTermWidget used as a plain terminal emulator: keyboard input is emitted by
// the sendData signal and display() draws bytes on screen.
class TerminalView : public QTermWidget
{
    Q_OBJECT
public:
    explicit TerminalView(QWidget *parent = nullptr);
    void display(const QByteArray &data);

private:
    void flush();

    int m_fd = -1;
    QByteArray m_queue;
    QSocketNotifier *m_writable = nullptr;
};
