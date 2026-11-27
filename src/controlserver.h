#pragma once
#include "serialsession.h"

#include <QJsonObject>
#include <QList>
#include <QPointer>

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
    QByteArray payload() const { return m_payload; }

private:
    friend class ControlServer;
    QPointer<QLocalSocket> m_socket;
    QJsonObject m_args;
    QByteArray m_payload;
    bool m_awaitingApproval = false;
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
    // Line ending appended to "send" requests that do not choose one.
    void setDefaultEol(const QByteArray &eol) { m_eol = eol; }

    RemoteRequest *pendingRequest() const;
    int pendingCount() const;
    void resolve(RemoteRequest *request, bool approved);

signals:
    void pendingChanged();
    void remoteActivity(const QString &description);

private:
    void accept();
    void handle(QLocalSocket *socket, const QByteArray &line);
    void handleSend(RemoteRequest *request);
    void perform(RemoteRequest *request);
    void startWait(RemoteRequest *request, qint64 cursor, const QString &pattern, int timeoutMs, int idleMs);
    QJsonObject status() const;
    QJsonObject outputSince(qint64 cursor, qint64 maxBytes, bool newest) const;
    void reply(RemoteRequest *request, QJsonObject body);
    void fail(RemoteRequest *request, const QString &message);
    void removePending(QObject *request);

    SerialSession *m_session;
    QLocalServer *m_server;
    Access m_access = Access::Confirm;
    QByteArray m_eol = "\r";
    QString m_error;
    QList<QObject *> m_pending;
};
