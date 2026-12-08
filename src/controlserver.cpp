// SPDX-License-Identifier: GPL-2.0-or-later
#include "controlserver.h"
#include "ipc.h"
#include "textutil.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QTimer>

namespace {
constexpr qint64 kDefaultReadBytes = 4096;
constexpr qint64 kMaxReadBytes = 64 * 1024;
constexpr qint64 kMaxHexBytes = 16 * 1024; // each byte takes three characters

QByteArray hexText(const QByteArray &raw)
{
    return raw.toHex(' ');
}

bool wantsHex(const QJsonObject &args)
{
    return args.value("format").toString() == QLatin1String("hex");
}

bool validFormat(const QJsonObject &args)
{
    const QString format = args.value("format").toString(QStringLiteral("text"));
    return format == QLatin1String("text") || format == QLatin1String("hex");
}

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

constexpr std::pair<const char *, QSerialPort::Parity> kParity[] = {
    {"none", QSerialPort::NoParity}, {"even", QSerialPort::EvenParity}, {"odd", QSerialPort::OddParity},
    {"mark", QSerialPort::MarkParity}, {"space", QSerialPort::SpaceParity}};
constexpr std::pair<const char *, QSerialPort::FlowControl> kFlow[] = {
    {"none", QSerialPort::NoFlowControl}, {"rtscts", QSerialPort::HardwareControl},
    {"xonxoff", QSerialPort::SoftwareControl}};
constexpr std::pair<const char *, QSerialPort::StopBits> kStopBits[] = {
    {"1", QSerialPort::OneStop}, {"1.5", QSerialPort::OneAndHalfStop}, {"2", QSerialPort::TwoStop}};

template <typename T, size_t N>
bool lookup(const std::pair<const char *, T> (&table)[N], const QString &name, T &value)
{
    for (const auto &[key, item] : table) {
        if (name == QLatin1String(key)) {
            value = item;
            return true;
        }
    }
    return false;
}

template <typename T, size_t N>
QString nameOf(const std::pair<const char *, T> (&table)[N], T value)
{
    for (const auto &[key, item] : table)
        if (item == value)
            return QString::fromLatin1(key);
    return {};
}

// Clients may only open serial ports known to the system, or the one the user
// selected: never an arbitrary device file, such as another terminal.
QString allowedPort(const QString &wanted, const QString &selected)
{
    if (wanted.isEmpty())
        return {};
    if (wanted == selected)
        return selected;
    const QString target = QFileInfo(wanted).canonicalFilePath(); // follows /dev/serial/by-id links
    const QList<QSerialPortInfo> ports = SerialSession::usablePorts();
    for (const QSerialPortInfo &info : ports) {
        if (wanted == info.portName() || wanted == info.systemLocation())
            return info.systemLocation();
        if (!target.isEmpty() && target == info.systemLocation())
            return wanted;
    }
    return {};
}

// In hexadecimal the letters may be written in either case.
QRegularExpression expression(const QString &pattern, bool hex = false)
{
    QRegularExpression::PatternOptions options = QRegularExpression::MultilineOption;
    if (hex)
        options |= QRegularExpression::CaseInsensitiveOption;
    return QRegularExpression(pattern, options);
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
    connect(m_session, &SerialSession::stateChanged, this, [this] {
        if (m_sequence) // the lines belong to a connection that is gone
            m_sequence->abort(false);
    });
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
    if (m_sequence)
        m_sequence->abort(true);
    while (RemoteRequest *request = pendingRequest()) {
        removePending(request);
        fail(request, tr("The user blocked remote actions."));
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
        fail(request, tr("The user denied this request."));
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
    } else if (command == "ports") {
        reply(request, ports());
    } else if (command == "send") {
        handleSend(request);
    } else if (command == "connect") {
        handleConnect(request);
    } else if (command == "disconnect") {
        handleDisconnect(request);
    } else if (command == "signals") {
        handleSignals(request);
    } else if (command == "read") {
        if (!validFormat(args))
            return fail(request, tr("Invalid parameter: %1").arg(QStringLiteral("format")));
        const bool hex = wantsHex(args);
        const qint64 maxBytes = qBound<qint64>(1, args.value("max_bytes").toInteger(kDefaultReadBytes),
                                               hex ? kMaxHexBytes : kMaxReadBytes);
        // Without a cursor, return the most recent output.
        const bool newest = !args.contains("cursor");
        const qint64 cursor = newest ? m_session->historyEnd() - maxBytes : args.value("cursor").toInteger();
        reply(request, outputSince(cursor, maxBytes, newest, hex));
    } else if (command == "wait") {
        const QString pattern = args.value("pattern").toString();
        if (pattern.isEmpty() || !expression(pattern).isValid())
            return fail(request, tr("Missing or invalid regular expression."));
        if (!validFormat(args))
            return fail(request, tr("Invalid parameter: %1").arg(QStringLiteral("format")));
        startWait(request, args.value("cursor").toInteger(m_session->historyEnd()), pattern,
                  args.value("timeout_ms").toInt(10000), 0, wantsHex(args));
    } else {
        fail(request, tr("Unknown command."));
    }
}

void ControlServer::handleSend(RemoteRequest *request)
{
    const QJsonObject &args = request->m_args;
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

    if (!validFormat(args))
        return fail(request, tr("Invalid parameter: %1").arg(QStringLiteral("format")));

    request->m_payload = payload;
    // Show the whole payload (up to a limit): the user approves exactly what is sent.
    QString shown = textutil::visible(payload);
    constexpr int kShown = 600;
    if (shown.size() > kShown)
        shown = shown.left(kShown) + tr("… (%1 bytes in total)").arg(payload.size());
    request->m_description = tr("%1 wants to send:  %2").arg(request->source(), shown);
    authorize(request);
}

void ControlServer::handleConnect(RemoteRequest *request)
{
    const QJsonObject &args = request->m_args;
    const SerialSettings selected = defaults();
    SerialSettings s = selected;

    const QString wanted = args.value("port").toString(selected.port);
    s.port = allowedPort(wanted, selected.port);
    if (s.port.isEmpty())
        return fail(request, tr("Unknown serial port \"%1\". Use the list of ports.").arg(textutil::visible(wanted.toUtf8())));
    if (args.contains("baud")) {
        const qint64 baud = args.value("baud").toInteger();
        if (baud < 1 || baud > 20000000)
            return fail(request, tr("Invalid parameter: %1").arg(QStringLiteral("baud")));
        s.baud = static_cast<qint32>(baud);
    }
    if (args.contains("data_bits")) {
        const int bits = args.value("data_bits").toInt();
        if (bits < 5 || bits > 8)
            return fail(request, tr("Invalid parameter: %1").arg(QStringLiteral("data_bits")));
        s.dataBits = static_cast<QSerialPort::DataBits>(bits);
    }
    if (args.contains("parity") && !lookup(kParity, args.value("parity").toString(), s.parity))
        return fail(request, tr("Invalid parameter: %1").arg(QStringLiteral("parity")));
    if (args.contains("stop_bits") && !lookup(kStopBits, args.value("stop_bits").toString(), s.stopBits))
        return fail(request, tr("Invalid parameter: %1").arg(QStringLiteral("stop_bits")));
    if (args.contains("flow") && !lookup(kFlow, args.value("flow").toString(), s.flow))
        return fail(request, tr("Invalid parameter: %1").arg(QStringLiteral("flow")));

    request->m_settings = s;
    const QString format = tr("%1 data bits, parity %2, stop bits %3, flow control %4")
                               .arg(int(s.dataBits))
                               .arg(nameOf(kParity, s.parity), nameOf(kStopBits, s.stopBits), nameOf(kFlow, s.flow));
    request->m_description = tr("%1 wants to connect to %2 at %3 (%4)")
                                 .arg(request->source(), textutil::visible(s.port.toUtf8()))
                                 .arg(s.baud)
                                 .arg(format);
    authorize(request);
}

void ControlServer::handleDisconnect(RemoteRequest *request)
{
    if (m_session->state() == SerialSession::State::Closed)
        return reply(request, status()); // nothing to do
    request->m_description = tr("%1 wants to disconnect from %2").arg(request->source(), m_session->settings().port);
    authorize(request);
}

void ControlServer::handleSignals(RemoteRequest *request)
{
    const QJsonObject &args = request->m_args;
    if (!m_session->isOpen())
        return fail(request, tr("The serial port is not connected."));

    // Either one step given directly, or a "sequence" of them.
    const bool sequence = args.contains("sequence");
    QJsonArray steps;
    if (sequence) {
        if (args.contains("dtr") || args.contains("rts") || args.contains("break") || args.contains("break_ms"))
            return fail(request, tr("Invalid parameter: %1").arg(QStringLiteral("sequence")));
        steps = args.value("sequence").toArray();
    } else {
        QJsonObject step;
        for (const char *name : {"dtr", "rts", "break", "break_ms"})
            if (args.contains(QLatin1String(name)))
                step.insert(QLatin1String(name), args.value(QLatin1String(name)));
        steps.append(step);
    }
    if (steps.isEmpty() || steps.size() > SignalSequence::kMaxSteps)
        return fail(request, tr("A sequence has from 1 to %1 steps.").arg(SignalSequence::kMaxSteps));

    QStringList text;
    int total = 0;
    bool anyLine = false;
    bool usesRts = false;
    for (const QJsonValue &value : std::as_const(steps)) {
        const QJsonObject o = value.toObject();
        SignalStep step;
        bool sendBreak = false;
        int breakMs = 250;
        for (auto it = o.begin(); it != o.end(); ++it) {
            const QString name = it.key();
            const QJsonValue v = it.value();
            const int ms = v.toInt(-1);
            if (name == "dtr" && v.isBool())
                step.dtr = v.toBool();
            else if (name == "rts" && v.isBool())
                step.rts = v.toBool();
            else if (name == "break" && v.isBool())
                sendBreak = v.toBool();
            else if (name == "break_ms" && ms >= 1 && ms <= SignalSequence::kMaxStepMs)
                breakMs = ms;
            else if (name == "delay_ms" && ms >= 0 && ms <= SignalSequence::kMaxStepMs)
                step.delayMs = ms;
            else
                return fail(request, tr("Invalid parameter: %1").arg(textutil::visible(name.toUtf8())));
        }
        QStringList parts;
        if (step.dtr)
            parts << QStringLiteral("DTR = %1").arg(int(*step.dtr));
        if (step.rts)
            parts << QStringLiteral("RTS = %1").arg(int(*step.rts));
        if (sendBreak) {
            step.breakMs = breakMs;
            parts << tr("BREAK for %1 ms").arg(breakMs);
        }
        anyLine = anyLine || !parts.isEmpty();
        usesRts = usesRts || step.rts.has_value();
        if (step.delayMs > 0)
            parts << tr("wait %1 ms").arg(step.delayMs);
        if (parts.isEmpty())
            return fail(request, tr("Give dtr, rts or break."));
        text << parts.join(QStringLiteral(", "));
        total += step.breakMs + step.delayMs;
        request->m_steps << step;
    }
    if (!anyLine)
        return fail(request, tr("Give dtr, rts or break."));
    if (total > SignalSequence::kMaxTotalMs)
        return fail(request, tr("The sequence takes longer than %1 ms.").arg(SignalSequence::kMaxTotalMs));
    if (usesRts && m_session->settings().flow == QSerialPort::HardwareControl)
        return fail(request, tr("RTS is managed by the hardware flow control."));
    request->m_stepText = text.join(QStringLiteral(" → "));
    request->m_description = tr("%1 wants to change signals of %2: %3")
                                 .arg(request->source(), m_session->settings().port, request->m_stepText);
    authorize(request);
}

void ControlServer::authorize(RemoteRequest *request)
{
    if (m_access == Access::Blocked)
        return fail(request, tr("The user blocked remote actions."));
    request->m_port = m_session->settings().port;
    if (m_access == Access::Free)
        return perform(request);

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
    const QString command = request->m_args.value("cmd").toString();
    if (command == "connect")
        return performConnect(request);
    // The user may have switched ports while the request waited for approval.
    if (m_session->settings().port != request->m_port)
        return fail(request, tr("The port changed since this request was made."));
    if (command == "send")
        return performSend(request);
    if (command == "signals")
        return performSignals(request);
    m_session->close();
    emit remoteControl(tr("%1 disconnected from %2").arg(request->source(), request->m_port));
    reply(request, status());
}

void ControlServer::performConnect(RemoteRequest *request)
{
    const bool wasOpen = m_session->isOpen();
    const SerialSettings previous = m_session->settings();
    const SerialSettings s = request->m_settings;
    if (!m_session->open(s)) {
        QString message = tr("Could not open %1: %2").arg(s.port, m_session->errorString());
        if (wasOpen && m_session->open(previous))
            message += QLatin1Char(' ') + tr("The previous connection was restored.");
        return fail(request, message);
    }
    emit remoteControl(tr("%1 connected to %2 at %3").arg(request->source(), textutil::visible(s.port.toUtf8())).arg(s.baud));
    reply(request, status());
}

void ControlServer::performSignals(RemoteRequest *request)
{
    if (m_sequence)
        return fail(request, tr("Another signal sequence is running."));
    SignalPins pins{[this](bool on) { return m_session->setDtr(on); },
                    [this](bool on) { return m_session->setRts(on); },
                    [this](bool on) { return m_session->setBreak(on); },
                    m_session->dtr(), m_session->rts()};
    // Owned by the server: once approved, the sequence completes even if the
    // client goes away, so that lines are not left halfway.
    auto *sequence = new SignalSequence(request->m_steps, std::move(pins), this);
    m_sequence = sequence;
    const QString source = request->source();
    const QString steps = request->m_stepText;
    connect(sequence, &SignalSequence::finished, this,
            [this, sequence, source, steps, client = QPointer<RemoteRequest>(request)](SignalSequence::Result result) {
                m_sequence = nullptr;
                sequence->deleteLater();
                QString message;
                if (result == SignalSequence::Result::Failed)
                    message = tr("The port did not accept: %1").arg(steps);
                else if (result == SignalSequence::Result::Aborted)
                    message = tr("The signal sequence was interrupted.");
                emit remoteControl(message.isEmpty() ? tr("%1 changed signals: %2").arg(source, steps) : message);
                if (!client)
                    return;
                if (message.isEmpty())
                    reply(client, status());
                else
                    fail(client, message);
            });
    sequence->start();
}

void ControlServer::performSend(RemoteRequest *request)
{
    const QJsonObject &args = request->m_args;
    const qint64 cursor = m_session->historyEnd();
    if (!m_session->write(request->m_payload, Origin::Remote))
        return fail(request, tr("Failed to write to the serial port."));
    emit remoteActivity(tr("%1 sent %2").arg(request->source(), textutil::visible(request->m_payload).left(60)));

    const QString expect = args.value("expect").toString();
    const int timeout = args.value("timeout_ms").toInt(3000);
    const bool hex = wantsHex(args);
    if (timeout <= 0)
        return reply(request, outputSince(cursor, hex ? kMaxHexBytes : kMaxReadBytes, false, hex));
    startWait(request, cursor, expect, timeout, args.value("idle_ms").toInt(500), hex);
}

SerialSettings ControlServer::defaults() const
{
    return m_defaults ? m_defaults() : m_session->settings();
}

QJsonObject ControlServer::ports() const
{
    const QString selected = defaults().port;
    QJsonArray list;
    bool listed = false;
    const QList<QSerialPortInfo> available = SerialSession::usablePorts();
    for (const QSerialPortInfo &info : available) {
        QJsonObject port{{"port", info.systemLocation()},
                         {"description", info.description()},
                         {"manufacturer", info.manufacturer()}};
        if (info.hasVendorIdentifier())
            port["usb_id"] = QStringLiteral("%1:%2")
                                 .arg(info.vendorIdentifier(), 4, 16, QLatin1Char('0'))
                                 .arg(info.productIdentifier(), 4, 16, QLatin1Char('0'));
        listed = listed || info.systemLocation() == selected;
        list.append(port);
    }
    if (!listed && !selected.isEmpty())
        list.append(QJsonObject{{"port", selected}, {"description", "selected by the user"}});
    return {{"ports", list}, {"selected", selected}};
}

// Replies when the pattern matches, or, without a pattern, once output has been
// quiet for idleMs. Always replies after timeoutMs.
void ControlServer::startWait(RemoteRequest *request, qint64 cursor, const QString &pattern, int timeoutMs, int idleMs,
                              bool hex)
{
    const qint64 limit = hex ? kMaxHexBytes : kMaxReadBytes;
    auto finish = [this, request, cursor, pattern, hex, limit](bool matched, bool timedOut) {
        if (!request->m_socket)
            return;
        QJsonObject body = outputSince(cursor, limit, true, hex);
        if (!pattern.isEmpty())
            body["matched"] = matched;
        body["timed_out"] = timedOut;
        reply(request, body);
    };
    auto matches = [this, cursor, pattern, hex, limit] {
        const QByteArray raw = m_session->history(qMax(cursor, m_session->historyEnd() - limit));
        const QString output = hex ? QString::fromLatin1(hexText(raw)) : textutil::plainText(raw);
        return expression(pattern, hex).match(output).hasMatch();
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
    const SerialSettings s = m_session->state() == SerialSession::State::Closed ? defaults() : m_session->settings();
    const SerialSession::State state = m_session->state();
    return {{"connected", state == SerialSession::State::Open},
            {"reconnecting", state == SerialSession::State::Reconnecting},
            {"port", s.port},
            {"baud", s.baud},
            {"data_bits", int(s.dataBits)},
            {"parity", nameOf(kParity, s.parity)},
            {"stop_bits", nameOf(kStopBits, s.stopBits)},
            {"flow", nameOf(kFlow, s.flow)},
            {"dtr", state == SerialSession::State::Open && m_session->dtr()},
            {"rts", state == SerialSession::State::Open && m_session->rts()},
            {"send_access", accessName(m_access)},
            {"cursor", m_session->historyEnd()}};
}

QJsonObject ControlServer::outputSince(qint64 cursor, qint64 maxBytes, bool newest, bool hex) const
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
    if (!hex) // do not split a character or an escape sequence between reads
        raw.truncate(textutil::completePrefix(raw));
    const qint64 next = from + raw.size();
    QJsonObject body{{"output", hex ? QString::fromLatin1(hexText(raw)) : textutil::plainText(raw)},
                     {"cursor", next},
                     {"truncated", truncated},
                     {"more", next < end && raw.size() > 0 && end - from > maxBytes}};
    if (hex) {
        body["format"] = QStringLiteral("hex");
        body["bytes"] = raw.size();
    }
    return body;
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
