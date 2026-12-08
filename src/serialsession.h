// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "echocolorizer.h"

#include <QSerialPort>
#include <QSerialPortInfo>
#include <QTimer>

struct SerialSettings {
    QString port;
    qint32 baud = 115200;
    QSerialPort::DataBits dataBits = QSerialPort::Data8;
    QSerialPort::Parity parity = QSerialPort::NoParity;
    QSerialPort::StopBits stopBits = QSerialPort::OneStop;
    QSerialPort::FlowControl flow = QSerialPort::NoFlowControl;
};

// Owns the serial port, reconnects after a device disappears and keeps a
// history of received bytes addressed by absolute offset.
class SerialSession : public QObject
{
    Q_OBJECT
public:
    enum class State { Closed, Open, Reconnecting };

    static constexpr qsizetype kHistoryBytes = 4 * 1024 * 1024;

    explicit SerialSession(QObject *parent = nullptr);

    bool open(const SerialSettings &settings);
    void close();
    bool write(const QByteArray &data, Origin origin);

    State state() const { return m_state; }
    bool isOpen() const { return m_state == State::Open; }
    const SerialSettings &settings() const { return m_settings; }
    QString errorString() const { return m_error; }
    void setAutoReconnect(bool on);

    // Ports backed by hardware, USB adapters first.
    static QList<QSerialPortInfo> usablePorts();

    bool setDtr(bool on);
    bool setRts(bool on);
    bool setBreak(bool on);
    bool sendBreak();
    bool dtr() const { return m_dtr; }
    bool rts() const { return m_rts; }

    qint64 historyStart() const { return m_historyStart; }
    qint64 historyEnd() const { return m_historyStart + m_history.size(); }
    QByteArray history(qint64 from, qint64 maxBytes = -1) const;

signals:
    void received(const QByteArray &data);
    void sent(const QByteArray &data, Origin origin);
    void stateChanged();
    void pinsChanged();

private:
    bool openPort();
    void setState(State state);
    void handleError(QSerialPort::SerialPortError error);

    QSerialPort m_port;
    QTimer m_retry;
    SerialSettings m_settings;
    State m_state = State::Closed;
    QString m_error;
    bool m_autoReconnect = true;
    bool m_dtr = false;
    bool m_rts = false;
    QByteArray m_history;
    qint64 m_historyStart = 0;
};
