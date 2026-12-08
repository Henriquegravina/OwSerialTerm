// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "serialsession.h"
#include "signalsequence.h"

#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <functional>

class QLocalServer;
class QLocalSocket;
class ControlServer;

// One request from a client. It is a child of its socket, so it disappears
// (together with a pending approval or wait) when the client goes away.
class RemoteRequest : public QObject
{
    Q_OBJECT
public:
    RemoteRequest(QLocalSocket *socket, const QJsonObject &args);

    QString source() const;
    // What the user is asked to approve.
    QString description() const { return m_description; }

private:
    friend class ControlServer;
    QPointer<QLocalSocket> m_socket;
    QJsonObject m_args;
    QByteArray m_payload;
    SerialSettings m_settings; // "connect": the port to open
    QString m_port;            // port in use when the request was made
    QString m_description;
    QList<SignalStep> m_steps; // "signals"
    QString m_stepText;
};

// Local socket API used by the owsterm command and its MCP server.
class ControlServer : public QObject
{
    Q_OBJECT
public:
    enum class Access { Free, Confirm, Blocked };

    ControlServer(SerialSession *session, QObject *parent = nullptr);

    bool listen(const QString &path);
    QString errorString() const { return m_error; }

    Access access() const { return m_access; }
    void setAccess(Access access);
    // Settings used for what a "connect" request leaves out (those on screen).
    void setSettingsProvider(std::function<SerialSettings()> provider) { m_defaults = std::move(provider); }
    // Line ending appended to "send" requests that do not choose one.
    void setDefaultEol(const QByteArray &eol) { m_eol = eol; }

    RemoteRequest *pendingRequest() const;
    int pendingCount() const;
    void resolve(RemoteRequest *request, bool approved);

signals:
    void pendingChanged();
    void remoteActivity(const QString &description);
    // The connection or its signals were changed by a client.
    void remoteControl(const QString &description);

private:
    void accept();
    void handle(QLocalSocket *socket, const QByteArray &line);
    void handleSend(RemoteRequest *request);
    void handleConnect(RemoteRequest *request);
    void handleDisconnect(RemoteRequest *request);
    void handleSignals(RemoteRequest *request);
    // Performs the request now or asks the user, according to the access mode.
    void authorize(RemoteRequest *request);
    void perform(RemoteRequest *request);
    void performSend(RemoteRequest *request);
    void performConnect(RemoteRequest *request);
    void performSignals(RemoteRequest *request);
    QJsonObject ports() const;
    SerialSettings defaults() const;
    void startWait(RemoteRequest *request, qint64 cursor, const QString &pattern, int timeoutMs, int idleMs, bool hex);
    QJsonObject status() const;
    // Output from cursor as plain text, or as raw bytes in hexadecimal.
    QJsonObject outputSince(qint64 cursor, qint64 maxBytes, bool newest, bool hex) const;
    void reply(RemoteRequest *request, QJsonObject body);
    void fail(RemoteRequest *request, const QString &message);
    void removePending(QObject *request);

    SerialSession *m_session;
    QPointer<SignalSequence> m_sequence;
    std::function<SerialSettings()> m_defaults;
    QLocalServer *m_server;
    Access m_access = Access::Confirm;
    QByteArray m_eol = "\r";
    QString m_error;
    QList<QObject *> m_pending;
};
