// SPDX-License-Identifier: GPL-2.0-or-later
// Command line client for OwSerialTerm. "owsterm mcp" runs an MCP server over
// stdio so that AI tools (Claude Code and others) can use the open serial port.
#include "i18n.h"
#include "ipc.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QSocketNotifier>
#include <QTimer>

#include <cerrno>
#include <cstdio>
#include <functional>
#include <unistd.h>

namespace {

// Sends one request to the application and calls done once with the reply.
// Deleting the returned object cancels the request.
QObject *request(const QJsonObject &body, QObject *parent, std::function<void(QJsonObject)> done)
{
    auto *socket = new QLocalSocket(parent);
    auto finish = [socket, done](const QJsonObject &reply) {
        socket->disconnect();
        socket->deleteLater();
        done(reply);
    };
    auto error = [finish](const QString &message) { finish({{"ok", false}, {"error", message}}); };

    QObject::connect(socket, &QLocalSocket::connected, socket, [socket, body] {
        socket->write(QJsonDocument(body).toJson(QJsonDocument::Compact) + '\n');
    });
    QObject::connect(socket, &QLocalSocket::readyRead, socket, [socket, finish] {
        if (socket->canReadLine())
            finish(QJsonDocument::fromJson(socket->readLine()).object());
    });
    QObject::connect(socket, &QLocalSocket::errorOccurred, socket, [error] {
        error(QCoreApplication::translate("owsterm", "No connection to OwSerialTerm (%1). Open the application.").arg(ipc::socketPath()));
    });
    QTimer::singleShot(ipc::kApprovalTimeoutMs + ipc::kMaxWaitMs + 5000, socket,
                       [error] { error(QCoreApplication::translate("owsterm", "The application did not answer in time.")); });
    QTimer::singleShot(0, socket, [socket] { socket->connectToServer(ipc::socketPath()); });
    return socket;
}

QJsonObject property(const char *type, const QString &description)
{
    return {{"type", type}, {"description", description}};
}

QJsonObject choice(const QString &description, const QJsonArray &values)
{
    QJsonObject o = property("string", description);
    o["enum"] = values;
    return o;
}

QJsonObject format()
{
    return choice("'text' (default) removes terminal control sequences. 'hex' returns the raw bytes as pairs such as "
                  "\"fe fe e0 94 fb fd\", for binary protocols; regular expressions then match that form.",
                  {"text", "hex"});
}

QJsonObject steps()
{
    const QJsonObject properties{{"dtr", property("boolean", "New state of DTR.")},
                                 {"rts", property("boolean", "New state of RTS.")},
                                 {"break", property("boolean", "true sends a BREAK.")},
                                 {"break_ms", property("integer", "Length of the BREAK (default 250, max 5000).")},
                                 {"delay_ms", property("integer", "Wait after this step (max 5000).")}};
    QJsonObject o = property("array", "Timed steps run in order under a single approval, at most 32 and 30 s in "
                                      "total. Use instead of dtr, rts and break.");
    o["items"] = QJsonObject{{"type", "object"}, {"properties", properties}};
    return o;
}

QJsonObject tool(const QString &name, const QString &description, const QJsonObject &properties,
                 const QJsonArray &required = {})
{
    return {{"name", name},
            {"description", description},
            {"inputSchema", QJsonObject{{"type", "object"}, {"properties", properties}, {"required", required}}}};
}

QJsonArray toolList()
{
    QJsonObject ending = property("string", "Line ending appended to the data. 'default' uses the one set in the app. "
                                            "Defaults to 'default' for text and 'none' for hex.");
    ending["enum"] = QJsonArray{"default", "none", "cr", "lf", "crlf"};
    return {
        tool("serial_status",
             "State of the serial port shared with the user in OwSerialTerm: connection, port, settings, DTR and RTS, "
             "your permission (send_access: free, confirm or blocked) and the current output cursor.",
             {}),
        tool("serial_ports",
             "List the serial ports of the computer and the one selected in OwSerialTerm.",
             {}),
        tool("serial_connect",
             "Open a serial port in OwSerialTerm, or reopen it with other settings. What you omit keeps the value "
             "shown in the app. Opening a port toggles DTR/RTS and may reset the device. In 'confirm' mode the user "
             "must approve it; if denied or blocked, do not retry, ask them.",
             {{"port", property("string", "Port from serial_ports, e.g. \"/dev/ttyUSB0\".")},
              {"baud", property("integer", "Baud rate.")},
              {"data_bits", property("integer", "5 to 8.")},
              {"parity", choice("Parity.", {"none", "even", "odd", "mark", "space"})},
              {"stop_bits", choice("Stop bits.", {"1", "1.5", "2"})},
              {"flow", choice("Flow control.", {"none", "rtscts", "xonxoff"})}}),
        tool("serial_disconnect",
             "Close the serial port. Subject to the same permission as serial_connect.",
             {}),
        tool("serial_signals",
             "Set the DTR and RTS lines or send a BREAK on the open port, once or as a timed sequence (reset, "
             "bootloader entry). If a step fails or the user blocks you, the lines return to their previous state. "
             "Subject to the same permission as serial_connect.",
             {{"dtr", property("boolean", "New state of DTR.")},
              {"rts", property("boolean", "New state of RTS.")},
              {"break", property("boolean", "true sends a BREAK.")},
              {"break_ms", property("integer", "Length of the BREAK (default 250, max 5000).")},
              {"sequence", steps()}}),
        tool("serial_send",
             "Send data to the serial device and return the output it produces. The user sees everything you send, in "
             "a different colour, and may be typing in the same session. In 'confirm' mode the user must approve each "
             "send. If the user denies or blocks a send, do not retry it; ask them. To send control keys use hex, "
             "for example \"03\" for Ctrl+C. The output usually starts with the device's echo of your command, so "
             "choose an expect pattern that the echo does not match.",
             {{"text", property("string", "Text to send. Give either text or hex.")},
              {"hex", property("string", "Bytes in hexadecimal, e.g. \"03\" or \"aa 55 01\".")},
              {"line_ending", ending},
              {"expect", property("string", "Regular expression to wait for in the output, such as a shell prompt.")},
              {"timeout_ms", property("integer", "Longest wait for output (default 3000, max 120000; 0 does not wait).")},
              {"idle_ms", property("integer", "Without expect: return after the output is quiet this long (default 500).")},
              {"format", format()}}),
        tool("serial_read",
             "Read what the serial device sent, as text or in hexadecimal. Pass the cursor from a previous result to "
             "get only newer output; omit it to get the latest output.",
             {{"cursor", property("integer", "Position returned by an earlier call.")},
              {"max_bytes", property("integer", "Maximum bytes to read (default 4096, max 65536; 16384 in hex).")},
              {"format", format()}}),
        tool("serial_wait",
             "Wait until the serial output matches a regular expression, without sending anything. Useful for boot "
             "messages or after asking the user to reset the device.",
             {{"pattern", property("string", "Regular expression to wait for.")},
              {"cursor", property("integer", "Search from this position (default: only new output).")},
              {"timeout_ms", property("integer", "Longest wait (default 10000, max 120000).")},
              {"format", format()}},
             {"pattern"}),
    };
}

// "dtr=off,rts=on,wait=100; rts=off" -> steps. Returns false on a syntax error.
bool parseSequence(const QString &text, QJsonArray &sequence)
{
    const QStringList parts = text.split(';', Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        QJsonObject step;
        const QStringList items = part.split(',', Qt::SkipEmptyParts);
        for (const QString &item : items) {
            const QString name = item.section('=', 0, 0).trimmed();
            const QString value = item.section('=', 1).trimmed();
            bool number = false;
            const int ms = value.toInt(&number);
            if ((name == "dtr" || name == "rts") && (value == "on" || value == "off")) {
                step[name] = value == "on";
            } else if (name == "break" && (value.isEmpty() || number)) {
                step["break"] = true;
                if (number)
                    step["break_ms"] = ms;
            } else if (name == "wait" && number) {
                step["delay_ms"] = ms;
            } else {
                return false;
            }
        }
        if (!step.isEmpty())
            sequence.append(step);
    }
    return !sequence.isEmpty();
}

class McpServer : public QObject
{
public:
    McpServer() : m_input(STDIN_FILENO, QSocketNotifier::Read)
    {
        connect(&m_input, &QSocketNotifier::activated, this, [this] { readInput(); });
    }

private:
    void readInput()
    {
        char chunk[4096];
        const ssize_t n = ::read(STDIN_FILENO, chunk, sizeof chunk);
        if (n < 0 && (errno == EINTR || errno == EAGAIN))
            return;
        if (n <= 0)
            return QCoreApplication::quit();
        m_buffer.append(chunk, n);
        qsizetype end;
        while ((end = m_buffer.indexOf('\n')) >= 0) {
            const QByteArray line = m_buffer.left(end);
            m_buffer.remove(0, end + 1);
            if (!line.trimmed().isEmpty())
                handle(line);
        }
    }

    void write(QJsonObject message)
    {
        message["jsonrpc"] = "2.0";
        const QByteArray data = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
        std::fwrite(data.constData(), 1, data.size(), stdout);
        std::fflush(stdout);
    }

    void error(const QJsonValue &id, int code, const QString &text)
    {
        write({{"id", id}, {"error", QJsonObject{{"code", code}, {"message", text}}}});
    }

    static QString key(const QJsonValue &id)
    {
        return QString::fromUtf8(QJsonDocument(QJsonArray{id}).toJson(QJsonDocument::Compact));
    }

    void handle(const QByteArray &line)
    {
        QJsonParseError parse;
        const QJsonDocument doc = QJsonDocument::fromJson(line, &parse);
        if (!doc.isObject())
            return error(QJsonValue::Null, -32700, "Parse error");
        const QJsonObject message = doc.object();
        const QString method = message.value("method").toString();
        const QJsonObject params = message.value("params").toObject();
        const QJsonValue id = message.value("id");

        if (!message.contains("id")) { // notification
            if (method == "notifications/cancelled") {
                // Closing the connection also withdraws a pending approval.
                delete m_running.take(key(params.value("requestId")));
            }
            return;
        }
        if (method == "initialize") {
            m_client = params.value("clientInfo").toObject().value("name").toString();
            write({{"id", id},
                   {"result", QJsonObject{
                                  {"protocolVersion", params.value("protocolVersion").toString("2025-06-18")},
                                  {"capabilities", QJsonObject{{"tools", QJsonObject{}}}},
                                  {"serverInfo", QJsonObject{{"name", "owserial"}, {"version", OWSERIAL_VERSION}}}}}});
        } else if (method == "ping") {
            write({{"id", id}, {"result", QJsonObject{}}});
        } else if (method == "tools/list") {
            write({{"id", id}, {"result", QJsonObject{{"tools", toolList()}}}});
        } else if (method == "tools/call") {
            call(id, params);
        } else if (!method.isEmpty()) {
            error(id, -32601, "Method not found");
        }
    }

    void call(const QJsonValue &id, const QJsonObject &params)
    {
        const QString name = params.value("name").toString();
        bool known = false;
        for (const QJsonValue &t : toolList())
            known = known || t.toObject().value("name").toString() == name;
        if (!known)
            return error(id, -32602, "Unknown tool");
        QJsonObject body = params.value("arguments").toObject();
        body["cmd"] = name.mid(int(qstrlen("serial_")));
        body["source"] = m_client.isEmpty() ? QCoreApplication::translate("owsterm", "AI") : m_client;
        const QString k = key(id);
        m_running.insert(k, request(body, this, [this, id, k](QJsonObject reply) {
            m_running.remove(k);
            const bool ok = reply.take("ok").toBool();
            const QString text = ok ? QString::fromUtf8(QJsonDocument(reply).toJson(QJsonDocument::Indented))
                                    : reply.value("error").toString();
            write({{"id", id},
                   {"result", QJsonObject{{"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", text}}}},
                                          {"isError", !ok}}}});
        }));
    }

    QSocketNotifier m_input;
    QByteArray m_buffer;
    QString m_client;
    QHash<QString, QObject *> m_running;
};

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("owsterm"));
    app.setApplicationVersion(QStringLiteral(OWSERIAL_VERSION));

    i18n::install(app);

    QCommandLineParser parser;
    parser.setApplicationDescription(QCoreApplication::translate("owsterm",
        "Interacts with the serial port open in OwSerialTerm.\n\n"
        "Commands:\n"
        "  status              connection state\n"
        "  ports               list serial ports\n"
        "  connect [port]      open a port\n"
        "  disconnect          close the port\n"
        "  signals             set DTR and RTS or send BREAK\n"
        "  send <text>         send text and show the answer\n"
        "  read                show recent output\n"
        "  wait <regex>        wait until the output matches the expression\n"
        "  mcp                 MCP server over stdio (for AI tools)"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("command"), QCoreApplication::translate("owsterm", "One of the commands above."));
    parser.addPositionalArgument(QStringLiteral("argument"), QCoreApplication::translate("owsterm", "Text or expression."),
                                 QStringLiteral("[argument]"));
    const QCommandLineOption hex("hex", QCoreApplication::translate("owsterm", "send: the argument is bytes in hexadecimal."));
    const QCommandLineOption eol("eol", QCoreApplication::translate("owsterm", "send: default, none, cr, lf or crlf."), "end");
    const QCommandLineOption expect("expect", QCoreApplication::translate("owsterm", "send: wait for this expression in the answer."), "regex");
    const QCommandLineOption timeout("timeout", QCoreApplication::translate("owsterm", "Longest wait in ms."), "ms");
    const QCommandLineOption json("json", QCoreApplication::translate("owsterm", "Show the full answer as JSON."));
    const QCommandLineOption baud("baud", QCoreApplication::translate("owsterm", "connect: baud rate."), "baud");
    const QCommandLineOption dataBits("data-bits", QCoreApplication::translate("owsterm", "connect: 5 to 8."), "n");
    const QCommandLineOption parity("parity", QCoreApplication::translate("owsterm", "connect: none, even, odd, mark or space."), "p");
    const QCommandLineOption stopBits("stop-bits", QCoreApplication::translate("owsterm", "connect: 1, 1.5 or 2."), "n");
    const QCommandLineOption flow("flow", QCoreApplication::translate("owsterm", "connect: none, rtscts or xonxoff."), "f");
    const QCommandLineOption dtr("dtr", QCoreApplication::translate("owsterm", "signals: on or off."), "on|off");
    const QCommandLineOption rts("rts", QCoreApplication::translate("owsterm", "signals: on or off."), "on|off");
    const QCommandLineOption sendBreak("break", QCoreApplication::translate("owsterm", "signals: send a BREAK."));
    const QCommandLineOption hexOutput("hex-output", QCoreApplication::translate("owsterm", "send, read, wait: show the received bytes in hexadecimal."));
    const QCommandLineOption sequence("sequence", QCoreApplication::translate("owsterm", "signals: timed steps, e.g. \"dtr=off,rts=on,wait=100; rts=off\"."), "steps");
    parser.addOptions({hex, eol, expect, timeout, json, baud, dataBits, parity, stopBits, flow, dtr, rts, sendBreak,
                       hexOutput, sequence});
    parser.process(app);

    const QStringList args = parser.positionalArguments();
    const QString command = args.value(0);

    if (command == "mcp") {
        McpServer server;
        return app.exec();
    }

    QJsonObject body{{"cmd", command}, {"source", "owsterm"}};
    const bool needsArgument = command == "send" || command == "wait";
    const QStringList commands{"status", "ports", "connect", "disconnect", "signals", "send", "read", "wait"};
    const qsizetype most = needsArgument || command == "connect" ? 2 : 1;
    if (!commands.contains(command) || args.size() > most || args.size() < (needsArgument ? 2 : 1))
        parser.showHelp(2);
    if (command == "connect") {
        if (args.size() > 1)
            body["port"] = args.at(1);
        // Invalid numbers become 0, which the application rejects.
        if (parser.isSet(baud))
            body["baud"] = parser.value(baud).toInt();
        if (parser.isSet(dataBits))
            body["data_bits"] = parser.value(dataBits).toInt();
        if (parser.isSet(parity))
            body["parity"] = parser.value(parity);
        if (parser.isSet(stopBits))
            body["stop_bits"] = parser.value(stopBits);
        if (parser.isSet(flow))
            body["flow"] = parser.value(flow);
    } else if (command == "signals") {
        for (const QCommandLineOption *pin : {&dtr, &rts}) {
            if (!parser.isSet(*pin))
                continue;
            const QString value = parser.value(*pin);
            if (value != "on" && value != "off")
                parser.showHelp(2);
            body[pin->names().first()] = value == "on";
        }
        if (parser.isSet(sendBreak))
            body["break"] = true;
        if (parser.isSet(sequence)) {
            QJsonArray list;
            if (!parseSequence(parser.value(sequence), list))
                parser.showHelp(2);
            body["sequence"] = list;
        }
    }
    if (command == "send") {
        body[parser.isSet(hex) ? "hex" : "text"] = args.at(1);
        if (parser.isSet(eol))
            body["line_ending"] = parser.value(eol);
        if (parser.isSet(expect))
            body["expect"] = parser.value(expect);
    } else if (command == "wait") {
        body["pattern"] = args.at(1);
    }
    if (parser.isSet(hexOutput))
        body["format"] = "hex";
    if (parser.isSet(timeout))
        body["timeout_ms"] = parser.value(timeout).toInt();

    request(body, &app, [&](const QJsonObject &reply) {
        const bool ok = reply.value("ok").toBool();
        const bool text = command == "send" || command == "read" || command == "wait";
        if (parser.isSet(json) || (ok && !text)) {
            std::fputs(QJsonDocument(reply).toJson().constData(), stdout);
        } else if (ok) {
            std::fputs(reply.value("output").toString().toUtf8().constData(), stdout);
            if (parser.isSet(hexOutput))
                std::fputc('\n', stdout);
        } else {
            std::fprintf(stderr, "owsterm: %s\n", reply.value("error").toString().toUtf8().constData());
        }
        // Exit status 1: error; 3: the expected text did not appear.
        const bool missed = reply.contains("matched") && !reply.value("matched").toBool();
        app.exit(!ok ? 1 : missed ? 3 : 0);
    });
    return app.exec();
}
