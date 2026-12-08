// SPDX-License-Identifier: GPL-2.0-or-later
#include "serialsession.h"

SerialSession::SerialSession(QObject *parent) : QObject(parent)
{
    m_retry.setInterval(1000);
    connect(&m_retry, &QTimer::timeout, this, [this] {
        if (openPort()) {
            m_retry.stop();
            setState(State::Open);
        }
    });
    connect(&m_port, &QSerialPort::readyRead, this, [this] {
        const QByteArray data = m_port.readAll();
        if (data.isEmpty())
            return;
        m_history += data;
        // Trim in blocks to avoid moving the buffer on every read.
        if (m_history.size() > kHistoryBytes + kHistoryBytes / 4) {
            const qsizetype drop = m_history.size() - kHistoryBytes;
            m_history.remove(0, drop);
            m_historyStart += drop;
        }
        emit received(data);
    });
    connect(&m_port, &QSerialPort::errorOccurred, this, &SerialSession::handleError);
}

bool SerialSession::open(const SerialSettings &settings)
{
    close();
    m_settings = settings;
    if (!openPort())
        return false;
    setState(State::Open);
    return true;
}

bool SerialSession::openPort()
{
    m_port.setPortName(m_settings.port);
    m_port.setBaudRate(m_settings.baud);
    m_port.setDataBits(m_settings.dataBits);
    m_port.setParity(m_settings.parity);
    m_port.setStopBits(m_settings.stopBits);
    m_port.setFlowControl(m_settings.flow);
    m_port.clearError();
    if (!m_port.open(QIODevice::ReadWrite)) {
        m_error = m_port.errorString();
        return false;
    }
    m_error.clear();
    // The driver asserts both lines when the port is opened.
    m_dtr = m_rts = true;
    return true;
}

void SerialSession::close()
{
    m_retry.stop();
    if (m_port.isOpen())
        m_port.close();
    setState(State::Closed);
}

bool SerialSession::write(const QByteArray &data, Origin origin)
{
    if (!isOpen() || data.isEmpty())
        return false;
    // Announce before writing so the echo is expected when it arrives.
    emit sent(data, origin);
    if (m_port.write(data) != data.size()) {
        m_error = m_port.errorString();
        return false;
    }
    return true;
}

void SerialSession::setAutoReconnect(bool on)
{
    m_autoReconnect = on;
    if (!on && m_state == State::Reconnecting)
        close();
}

QList<QSerialPortInfo> SerialSession::usablePorts()
{
    QList<QSerialPortInfo> usb, other;
    const QList<QSerialPortInfo> all = QSerialPortInfo::availablePorts();
    for (const QSerialPortInfo &info : all) {
        // Hide the placeholder ttyS* entries that have no hardware behind them.
        if (info.hasVendorIdentifier())
            usb << info;
        else if (!info.portName().startsWith(QLatin1String("ttyS")))
            other << info;
    }
    return usb + other;
}

bool SerialSession::setDtr(bool on)
{
    const bool ok = isOpen() && m_port.setDataTerminalReady(on);
    if (ok)
        m_dtr = on;
    emit pinsChanged(); // also restores the interface after a failure
    return ok;
}

bool SerialSession::setRts(bool on)
{
    const bool ok = isOpen() && m_settings.flow != QSerialPort::HardwareControl && m_port.setRequestToSend(on);
    if (ok)
        m_rts = on;
    emit pinsChanged();
    return ok;
}

bool SerialSession::setBreak(bool on)
{
    return isOpen() && m_port.setBreakEnabled(on);
}

bool SerialSession::sendBreak()
{
    if (!setBreak(true))
        return false;
    QTimer::singleShot(250, this, [this] { setBreak(false); });
    return true;
}

QByteArray SerialSession::history(qint64 from, qint64 maxBytes) const
{
    from = qBound(historyStart(), from, historyEnd());
    return m_history.mid(from - m_historyStart, maxBytes);
}

void SerialSession::setState(State state)
{
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged();
}

void SerialSession::handleError(QSerialPort::SerialPortError error)
{
    // Other errors (unsupported ioctl, open failures) are reported by their callers.
    if (error != QSerialPort::ResourceError || m_state != State::Open)
        return;
    m_error = m_port.errorString();
    m_port.close();
    if (m_autoReconnect) {
        m_retry.start();
        setState(State::Reconnecting);
    } else {
        setState(State::Closed);
    }
}
