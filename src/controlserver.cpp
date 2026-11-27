#include "controlserver.h"
#include "ipc.h"
#include "textutil.h"

#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QTimer>

namespace {
constexpr qint64 kDefaultReadBytes = 4096;
constexpr qint64 kMaxReadBytes = 64 * 1024;

QString accessName(ControlServer::Access access)
{
    switch (access) {
    case ControlServer::Access::Free:
        return QStringLiteral("free");
    case ControlServer::Access::Confirm:
        return QStringLiteral("confirm");
    case ControlServer::Access::Blocked:
        break;
    }
    return QStringLiteral("blocked");
}

QRegularExpression expression(const QString &pattern)
{
    return QRegularExpression(pattern, QRegularExpression::MultilineOption);
}
} // namespace

RemoteRequest::RemoteRequest(QLocalSocket *socket, const QJsonObject &args)
    : QObject(socket), m_socket(socket), m_args(args)
{
}

QString RemoteRequest::source() const
{
    const QString name = m_args.value("source").toString().left(40);
    return name.isEmpty() ? tr("remote") : textutil::visible(name.toUtf8());
}

ControlServer::ControlServer(SerialSession *session, QObject *parent)
    : QObject(parent), m_session(session), m_server(new QLocalServer(this))
{
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server, &QLocalServer::newConnection, this, &ControlServer::accept);
}

bool ControlServer::listen(const QString &path)
{
    QLocalSocket probe;
    probe.connectToServer(path);
    if (probe.waitForConnected(200)) {
        m_error = tr("another window is already serving %1").arg(path);
        return false;
    }
    QLocalServer::removeServer(path); // stale socket from a previous run
    if (!m_server->listen(path)) {
        m_error = m_server->errorString();
        return false;
    }
    return true;
}

void ControlServer::setAccess(Access access)
{
    m_access = access;
    if (access != Access::Blocked)
        return;
    while (RemoteRequest *request = pendingRequest()) {
        removePending(request);
        fail(request, tr("The user blocked remote sending."));
    }
}

RemoteRequest *ControlServer::pendingRequest() const
{
    return m_pending.isEmpty() ? nullptr : static_cast<RemoteRequest *>(m_pending.first());
}

int ControlServer::pendingCount() const
{
    return m_pending.size();
}

void ControlServer::resolve(RemoteRequest *request, bool approved)
{
    if (!m_pending.contains(request))
        return;
    removePending(request);
    if (approved)
        perform(request);
    else
        fail(request, tr("The user denied this send."));
}

void ControlServer::removePending(QObject *request)
{
    if (m_pending.removeOne(request))
        emit pendingChanged();
}

void ControlServer::accept()
{
    while (QLocalSocket *socket = m_server->nextPendingConnection()) {
        socket->setReadBufferSize(ipc::kMaxRequestBytes);
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] {
            while (socket->canReadLine())
                handle(socket, socket->readLine());
            if (socket->bytesAvailable() >= ipc::kMaxRequestBytes)
                socket->abort();
        });
    }
}

void ControlServer::handle(QLocalSocket *socket, const QByteArray &line)
{
    const QJsonObject args = QJsonDocument::fromJson(line).object();
    auto *request = new RemoteRequest(socket, args);
    const QString command = args.value("cmd").toString();

    if (command == "status") {
        reply(request, status());
    } else if (command == "send") {
        handleSend(request);
    } else if (command == "read") {
        const qint64 maxBytes = qBound<qint64>(1, args.value("max_bytes").toInteger(kDefaultReadBytes), kMaxReadBytes);
        // Without a cursor, return the most recent output.
        const bool newest = !args.contains("cursor");
        const qint64 cursor = newest ? m_session->historyEnd() - maxBytes : args.value("cursor").toInteger();
        reply(request, outputSince(cursor, maxBytes, newest));
    } else if (command == "wait") {
        const QString pattern = args.value("pattern").toString();
        if (pattern.isEmpty() || !expression(pattern).isValid())
            return fail(request, tr("Missing or invalid regular expression."));
        startWait(request, args.value("cursor").toInteger(m_session->historyEnd()), pattern,
                  args.value("timeout_ms").toInt(10000), 0);
    } else {
        fail(request, tr("Unknown command."));
    }
}

void ControlServer::handleSend(RemoteRequest *request)
{
    const QJsonObject &args = request->m_args;
    if (m_access == Access::Blocked)
        return fail(request, tr("Remote sending is blocked by the user."));
    if (!m_session->isOpen())
        return fail(request, tr("The serial port is not connected."));

    const bool hasText = args.contains("text");
    if (hasText == args.contains("hex"))
        return fail(request, tr("Give either \"text\" or \"hex\" (only one)."));

    QByteArray payload;
    if (hasText) {
        payload = args.value("text").toString().toUtf8();
    } else {
        static const QRegularExpression valid(QStringLiteral("^(\\s*[0-9A-Fa-f]{2})+\\s*$"));
        const QString hex = args.value("hex").toString();
        if (!valid.match(hex).hasMatch())
            return fail(request, tr("Invalid hexadecimal; use pairs such as \"03 0d\"."));
        payload = QByteArray::fromHex(hex.toLatin1());
    }

    // Text gets a line ending by default; raw hex does not.
    const QString eol = args.value("line_ending").toString(hasText ? QStringLiteral("default") : QStringLiteral("none"));
    if (eol == "default")
        payload += m_eol;
    else if (eol == "cr")
        payload += '\r';
    else if (eol == "lf")
        payload += '\n';
    else if (eol == "crlf")
        payload += "\r\n";
    else if (eol != "none")
        return fail(request, tr("Invalid line_ending."));

    if (payload.isEmpty())
        return fail(request, tr("Nothing to send."));
    const QString expect = args.value("expect").toString();
    if (!expression(expect).isValid())
        return fail(request, tr("Invalid regular expression in \"expect\"."));

    request->m_payload = payload;
    if (m_access == Access::Free)
        return perform(request);

    request->m_awaitingApproval = true;
    m_pending.append(request);
    connect(request, &QObject::destroyed, this, &ControlServer::removePending);
    QTimer::singleShot(ipc::kApprovalTimeoutMs, request, [this, request] {
        if (m_pending.contains(request)) {
            removePending(request);
            fail(request, tr("The user did not answer the confirmation request."));
        }
    });
    emit pendingChanged();
}

void ControlServer::perform(RemoteRequest *request)
{
    request->m_awaitingApproval = false;
    const QJsonObject &args = request->m_args;
    const qint64 cursor = m_session->historyEnd();
    if (!m_session->write(request->m_payload, Origin::Remote))
        return fail(request, tr("Failed to write to the serial port."));
    emit remoteActivity(tr("%1 sent %2").arg(request->source(), textutil::visible(request->m_payload).left(60)));

    const QString expect = args.value("expect").toString();
    const int timeout = args.value("timeout_ms").toInt(3000);
    if (timeout <= 0)
        return reply(request, outputSince(cursor, kMaxReadBytes, false));
    startWait(request, cursor, expect, timeout, args.value("idle_ms").toInt(500));
}

// Replies when the pattern matches, or, without a pattern, once output has been
// quiet for idleMs. Always replies after timeoutMs.
void ControlServer::startWait(RemoteRequest *request, qint64 cursor, const QString &pattern, int timeoutMs, int idleMs)
{
    auto finish = [this, request, cursor, pattern](bool matched, bool timedOut) {
        if (!request->m_socket)
            return;
        QJsonObject body = outputSince(cursor, kMaxReadBytes, true);
        if (!pattern.isEmpty())
            body["matched"] = matched;
        body["timed_out"] = timedOut;
        reply(request, body);
    };
    auto matches = [this, cursor, pattern] {
        const qint64 from = qMax(cursor, m_session->historyEnd() - kMaxReadBytes);
        return expression(pattern).match(textutil::plainText(m_session->history(from))).hasMatch();
    };

    auto *timeout = new QTimer(request);
    timeout->setSingleShot(true);
    connect(timeout, &QTimer::timeout, request, [finish] { finish(false, true); });
    timeout->start(qBound(1, timeoutMs, ipc::kMaxWaitMs));

    if (!pattern.isEmpty()) {
        if (matches())
            return finish(true, false);
        connect(m_session, &SerialSession::received, request, [finish, matches] {
            if (matches())
                finish(true, false);
        });
    } else {
        auto *idle = new QTimer(request);
        idle->setSingleShot(true);
        idle->setInterval(qBound(10, idleMs, ipc::kMaxWaitMs));
        connect(idle, &QTimer::timeout, request, [finish] { finish(false, false); });
        connect(m_session, &SerialSession::received, idle, qOverload<>(&QTimer::start));
    }
}

QJsonObject ControlServer::status() const
{
    const SerialSettings &s = m_session->settings();
    const SerialSession::State state = m_session->state();
    return {{"connected", state == SerialSession::State::Open},
            {"reconnecting", state == SerialSession::State::Reconnecting},
            {"port", s.port},
            {"baud", s.baud},
            {"send_access", accessName(m_access)},
            {"cursor", m_session->historyEnd()}};
}

QJsonObject ControlServer::outputSince(qint64 cursor, qint64 maxBytes, bool newest) const
{
    const qint64 end = m_session->historyEnd();
    const qint64 start = m_session->historyStart();
    qint64 from = qBound(start, cursor, end);
    bool truncated = cursor >= 0 && cursor < start;
    if (newest && end - from > maxBytes) {
        from = end - maxBytes;
        truncated = true;
    }
    QByteArray raw = m_session->history(from, maxBytes);
    raw.truncate(textutil::completePrefix(raw));
    const qint64 next = from + raw.size();
    return {{"output", textutil::plainText(raw)},
            {"cursor", next},
            {"truncated", truncated},
            {"more", next < end && raw.size() > 0 && end - from > maxBytes}};
}

void ControlServer::reply(RemoteRequest *request, QJsonObject body)
{
    if (!body.contains("ok"))
        body["ok"] = true;
    if (QLocalSocket *socket = request->m_socket) {
        socket->write(QJsonDocument(body).toJson(QJsonDocument::Compact) + '\n');
        socket->flush();
    }
    request->m_socket = nullptr;
    request->disconnect(this);
    m_session->disconnect(request);
    request->deleteLater();
}

void ControlServer::fail(RemoteRequest *request, const QString &message)
{
    reply(request, {{"ok", false}, {"error", message}});
}
