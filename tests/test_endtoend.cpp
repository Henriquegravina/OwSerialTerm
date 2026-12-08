// SPDX-License-Identifier: GPL-2.0-or-later
// Runs the real window against a pseudo terminal that plays the serial device,
// and drives it with the owsterm program.
#include "helpdialog.h"
#include "i18n.h"
#include "mainwindow.h"
#include "terminalview.h"

#include <QApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QProcess>
#include <QSignalSpy>
#include <QSocketNotifier>
#include <QTemporaryDir>
#include <QTest>

#include <fcntl.h>
#include <pty.h>
#include <termios.h>
#include <unistd.h>

class TestEndToEnd : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_device = -1, m_slave = -1;
    QString m_port;
    QByteArray m_fromHost, m_line;
    std::unique_ptr<QSocketNotifier> m_notifier;
    std::unique_ptr<MainWindow> m_window;

    // A tiny shell: echoes input and answers each line.
    void deviceRead()
    {
        char buffer[1024];
        const ssize_t n = ::read(m_device, buffer, sizeof buffer);
        for (ssize_t i = 0; i < n; ++i) {
            m_fromHost += buffer[i];
            if (buffer[i] == '\r') {
                deviceWrite("\r\nyou said: " + m_line + "\r\n$ ");
                m_line.clear();
            } else {
                m_line += buffer[i];
                deviceWrite(QByteArray(1, buffer[i]));
            }
        }
    }
    void deviceWrite(const QByteArray &data) { QCOMPARE(::write(m_device, data.constData(), data.size()), data.size()); }

    std::unique_ptr<QProcess> owsterm(const QStringList &args)
    {
        auto process = std::make_unique<QProcess>();
        process->start(OWSTERM_PATH, args);
        return process;
    }
    bool finished(QProcess &p) { return QTest::qWaitFor([&] { return p.state() == QProcess::NotRunning; }, 10000); }
    QString screen()
    {
        m_terminal()->setSelectionStart(0, 0);
        m_terminal()->setSelectionEnd(m_terminal()->screenLinesCount() - 1, m_terminal()->screenColumnsCount() - 1);
        return m_terminal()->selectedText(true);
    }
    TerminalView *m_terminal() { return m_window->terminal(); }
    void access(ControlServer::Access a) { m_window->server()->setAccess(a); }

private slots:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        qputenv("OWSERIAL_SOCKET", (m_dir.path() + "/api.sock").toUtf8());
        char name[128];
        termios tio{};
        cfmakeraw(&tio);
        QCOMPARE(openpty(&m_device, &m_slave, name, &tio, nullptr), 0);
        fcntl(m_device, F_SETFD, FD_CLOEXEC);
        fcntl(m_slave, F_SETFD, FD_CLOEXEC);
        m_port = QString::fromLocal8Bit(name);
        m_notifier = std::make_unique<QSocketNotifier>(m_device, QSocketNotifier::Read);
        connect(m_notifier.get(), &QSocketNotifier::activated, this, [this] { deviceRead(); });

        m_window = std::make_unique<MainWindow>();
        m_window->startServer(m_dir.path() + "/api.sock");
        m_window->show();
        QVERIFY2(m_window->connectPort(m_port, 115200), qPrintable(m_window->session()->errorString()));
        access(ControlServer::Access::Free);
    }
    void cleanupTestCase()
    {
        m_window.reset();
        m_notifier.reset();
        ::close(m_device);
        ::close(m_slave);
    }

    void userTypingReachesDeviceAndScreen()
    {
        QTest::keyClicks(QApplication::focusWidget() ? QApplication::focusWidget() : m_terminal()->focusProxy(), "hi");
        QTest::keyClick(QApplication::focusWidget() ? QApplication::focusWidget() : m_terminal()->focusProxy(), Qt::Key_Return);
        QTRY_VERIFY(m_fromHost.endsWith("hi\r"));
        QTRY_VERIFY2(screen().contains("you said: hi"), qPrintable(screen()));
    }
    void remoteSendReturnsOutput()
    {
        auto p = owsterm({"send", "version", "--expect", "\\$ $"});
        QVERIFY(finished(*p));
        const QByteArray out = p->readAllStandardOutput();
        QCOMPARE(p->exitCode(), 0);
        QVERIFY2(out.contains("you said: version"), out.constData());
        QTRY_VERIFY(screen().contains("you said: version"));
    }
    void missingExpectedTextExitsWith3()
    {
        auto p = owsterm({"send", "x", "--expect", "never", "--timeout", "200"});
        QVERIFY(finished(*p));
        QCOMPARE(p->exitCode(), 3);
    }
    void blockedSendsNothing()
    {
        access(ControlServer::Access::Blocked);
        const QByteArray before = m_fromHost;
        auto p = owsterm({"send", "forbidden"});
        QVERIFY(finished(*p));
        QCOMPARE(p->exitCode(), 1);
        QCOMPARE(m_fromHost, before);
        auto read = owsterm({"read"});
        QVERIFY(finished(*read));
        QCOMPARE(read->exitCode(), 0);
    }
    void confirmWaitsForUser()
    {
        access(ControlServer::Access::Confirm);
        const QByteArray before = m_fromHost;
        auto denied = owsterm({"send", "denied-cmd"});
        QTRY_VERIFY(m_window->server()->pendingRequest());
        QCOMPARE(m_fromHost, before);
        m_window->server()->resolve(m_window->server()->pendingRequest(), false);
        QVERIFY(finished(*denied));
        QCOMPARE(denied->exitCode(), 1);
        QCOMPARE(m_fromHost, before);

        auto allowed = owsterm({"send", "approved-cmd"});
        QTRY_VERIFY(m_window->server()->pendingRequest());
        m_window->server()->resolve(m_window->server()->pendingRequest(), true);
        QVERIFY(finished(*allowed));
        QCOMPARE(allowed->exitCode(), 0);
        QVERIFY(m_fromHost.endsWith("approved-cmd\r"));
    }
    void abandonedRequestIsWithdrawn()
    {
        access(ControlServer::Access::Confirm);
        auto p = owsterm({"send", "gave-up"});
        QTRY_VERIFY(m_window->server()->pendingRequest());
        p->kill();
        QVERIFY(finished(*p));
        QTRY_VERIFY(!m_window->server()->pendingRequest());
        QVERIFY(!m_fromHost.contains("gave-up"));
    }
    void mcpProtocol()
    {
        access(ControlServer::Access::Free);
        auto p = owsterm({"mcp"});
        QByteArray output;
        auto roundTrip = [&](const QByteArray &line) {
            p->write(line + '\n');
            if (!QTest::qWaitFor([&] { output += p->readAllStandardOutput(); return output.contains('\n'); }, 10000))
                return QJsonObject();
            const qsizetype end = output.indexOf('\n');
            const QJsonObject o = QJsonDocument::fromJson(output.left(end)).object();
            output.remove(0, end + 1);
            return o;
        };
        auto init = roundTrip(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","clientInfo":{"name":"teste"}}})");
        QCOMPARE(init["result"].toObject()["serverInfo"].toObject()["name"].toString(), "owserial");
        p->write(R"({"jsonrpc":"2.0","method":"notifications/initialized"})" "\n");
        auto list = roundTrip(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
        QCOMPARE(list["result"].toObject()["tools"].toArray().size(), 8);
        auto sent = roundTrip(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"serial_send","arguments":{"text":"from-ai"}}})");
        QVERIFY(!sent["result"].toObject()["isError"].toBool());
        QVERIFY(sent["result"].toObject()["content"].toArray()[0].toObject()["text"].toString().contains("you said: from-ai"));

        // Cancelling a call withdraws its pending approval.
        access(ControlServer::Access::Confirm);
        p->write(R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"serial_send","arguments":{"text":"cancelled-cmd"}}})" "\n");
        QTRY_VERIFY(m_window->server()->pendingRequest());
        p->write(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":4}})" "\n");
        QTRY_VERIFY(!m_window->server()->pendingRequest());

        p->closeWriteChannel();
        QVERIFY(finished(*p));
    }
    void remoteControlsConnection()
    {
        access(ControlServer::Access::Free);
        SerialSession *session = m_window->session();
        auto run = [&](const QStringList &args) {
            auto p = owsterm(args);
            if (!finished(*p))
                return std::pair(-1, QByteArray());
            return std::pair(p->exitCode(), p->readAllStandardOutput() + p->readAllStandardError());
        };
        auto [code, out] = run({"ports"});
        QCOMPARE(code, 0);
        QVERIFY2(out.contains(m_port.toUtf8()), out.constData());

        QCOMPARE(run({"disconnect"}).first, 0);
        QVERIFY(!session->isOpen());
        QTRY_VERIFY(screen().contains("[owsterm ")); // notice, in any language

        // The port selected by the user may be reopened with other settings.
        QCOMPARE(run({"connect", "--baud", "9600", "--parity", "even"}).first, 0);
        QVERIFY(session->isOpen());
        QCOMPARE(session->settings().baud, 9600);
        QCOMPARE(session->settings().parity, QSerialPort::EvenParity);
        QCOMPARE(run({"send", "again"}).first, 0);
        QVERIFY(m_fromHost.endsWith("again\r"));

        // Anything else that is not a serial port is refused, as are bad values.
        for (const QStringList &args : {QStringList{"connect", "/dev/null"}, QStringList{"connect", "/dev/pts/ptmx"},
                                        QStringList{"connect", "--baud", "abc"}, QStringList{"connect", "--flow", "x"},
                                        QStringList{"signals"}}) {
            QCOMPARE(run(args).first, 1);
            QVERIFY(session->isOpen());
            QCOMPARE(session->settings().port, m_port);
        }
        QCOMPARE(run({"connect", "--baud", "115200", "--parity", "none"}).first, 0);
    }
    void binaryDataInHex()
    {
        access(ControlServer::Access::Free);
        // The device echoes the bytes, including ones that are not text.
        auto p = owsterm({"send", "--hex", "fe fe 00 1b ff fd", "--hex-output", "--expect", "FF FD", "--json"});
        QVERIFY(finished(*p));
        QCOMPARE(p->exitCode(), 0);
        const QJsonObject sent = QJsonDocument::fromJson(p->readAllStandardOutput()).object();
        QCOMPARE(sent["output"].toString(), "fe fe 00 1b ff fd");
        QCOMPARE(sent["bytes"].toInt(), 6);

        auto read = owsterm({"read", "--hex-output"});
        QVERIFY(finished(*read));
        QVERIFY(read->readAllStandardOutput().endsWith("fe fe 00 1b ff fd\n"));

        auto wait = owsterm({"wait", "aa bb", "--hex-output", "--timeout", "5000"});
        QTest::qWait(300);
        deviceWrite(QByteArray::fromHex("aabb"));
        QVERIFY(finished(*wait));
        QCOMPARE(wait->exitCode(), 0);
        QCOMPARE(wait->readAllStandardOutput(), QByteArray("aa bb\n"));
        deviceWrite("\x1b\\\r\n"); // end the escape sequence started above
    }
    void sequencesAreValidatedAndApprovedOnce()
    {
        access(ControlServer::Access::Free);
        for (const char *bad : {"wait=100", "dtr=on,wait=9000",
                                "dtr=on,wait=5000;dtr=on,wait=5000;dtr=on,wait=5000;dtr=on,wait=5000;"
                                "dtr=on,wait=5000;dtr=on,wait=5000;dtr=on,wait=5000"}) {
            auto p = owsterm({"signals", "--sequence", bad});
            QVERIFY(finished(*p));
            QCOMPARE(p->exitCode(), 1);
        }
        auto syntax = owsterm({"signals", "--sequence", "dtr=maybe"});
        QVERIFY(finished(*syntax));
        QCOMPARE(syntax->exitCode(), 2);

        access(ControlServer::Access::Confirm);
        auto asked = owsterm({"signals", "--sequence", "dtr=off,rts=on,wait=100; rts=off,break=20"});
        QTRY_VERIFY(m_window->server()->pendingRequest());
        const QString text = m_window->server()->pendingRequest()->description();
        for (const char *part : {"DTR = 0", "RTS = 1", "100 ms", "RTS = 0", "20 ms"})
            QVERIFY2(text.contains(part), qPrintable(text));
        QCOMPARE(m_window->server()->pendingCount(), 1);
        m_window->server()->resolve(m_window->server()->pendingRequest(), false);
        QVERIFY(finished(*asked));
        QCOMPARE(asked->exitCode(), 1);
    }
    void lineEndingsAndBreak()
    {
        access(ControlServer::Access::Free);
        const std::pair<const char *, QByteArray> endings[] = {
            {"default", "\r"}, {"cr", "\r"}, {"lf", "\n"}, {"crlf", "\r\n"}, {"none", ""}};
        for (const auto &[name, bytes] : endings) {
            m_fromHost.clear();
            auto p = owsterm({"send", "--eol", name, "--timeout", "300", "eol"});
            QVERIFY(finished(*p));
            QCOMPARE(p->exitCode(), 0);
            QTRY_COMPARE(m_fromHost, "eol" + bytes);
        }
        auto invalid = owsterm({"send", "--eol", "tab", "eol"});
        QVERIFY(finished(*invalid));
        QCOMPARE(invalid->exitCode(), 1);
        auto brk = owsterm({"signals", "--break"});
        QVERIFY(finished(*brk));
        QVERIFY2(brk->exitCode() == 0, brk->readAllStandardError().constData());
        deviceWrite("\r\n");
        m_line.clear();
    }
    void optionsGoBeforeDoubleDash()
    {
        auto right = owsterm({"wait", "--timeout", "100", "--", "--- missing"});
        QVERIFY(finished(*right));
        QCOMPARE(right->exitCode(), 3);
        auto wrong = owsterm({"wait", "--", "--- missing", "--timeout", "100"});
        QVERIFY(finished(*wrong));
        QCOMPARE(wrong->exitCode(), 2);
    }
    void controlNeedsPermission()
    {
        SerialSession *session = m_window->session();
        for (const QStringList &args : {QStringList{"disconnect"}, QStringList{"connect", "--baud", "300"},
                                        QStringList{"signals", "--dtr", "off"}}) {
            access(ControlServer::Access::Blocked);
            auto blocked = owsterm(args);
            QVERIFY(finished(*blocked));
            QCOMPARE(blocked->exitCode(), 1);

            access(ControlServer::Access::Confirm);
            auto asked = owsterm(args);
            QTRY_VERIFY(m_window->server()->pendingRequest());
            QVERIFY(m_window->server()->pendingRequest()->description().contains(m_port));
            m_window->server()->resolve(m_window->server()->pendingRequest(), false);
            QVERIFY(finished(*asked));
            QCOMPARE(asked->exitCode(), 1);
            QVERIFY(session->isOpen());
            QVERIFY(session->dtr());
            QCOMPARE(session->settings().baud, 115200);
        }
        auto allowed = owsterm({"disconnect"});
        QTRY_VERIFY(m_window->server()->pendingRequest());
        m_window->server()->resolve(m_window->server()->pendingRequest(), true);
        QVERIFY(finished(*allowed));
        QCOMPARE(allowed->exitCode(), 0);
        QVERIFY(!session->isOpen());
        QVERIFY(m_window->connectPort(m_port, 115200));
    }
    void helpHasPromptForAi()
    {
        HelpDialog help;
        help.showPage(HelpDialog::AiPrompt);
        const auto *prompt = help.findChild<QPlainTextEdit *>("aiPrompt");
        QVERIFY(prompt);
        const QString text = prompt->toPlainText();
        QVERIFY(!text.contains("{OWSTERM}"));
        for (const char *name : {"serial_status", "serial_ports", "serial_connect", "serial_disconnect", "serial_signals", "serial_send",
                                 "serial_read", "serial_wait", "owsterm"})
            QVERIFY2(text.contains(name), name);
        const QString image = qEnvironmentVariable("OWSERIAL_HELP_SCREENSHOT");
        if (!image.isEmpty())
            QVERIFY(help.grab().save(image));
    }
    void screenshot()
    {
        const QString path = qEnvironmentVariable("OWSERIAL_SCREENSHOT");
        if (path.isEmpty())
            QSKIP("set OWSERIAL_SCREENSHOT to save an image");
        access(ControlServer::Access::Free);
        m_terminal()->clear();
        deviceWrite("\r\n\x1b[32mdevice ready\x1b[0m\r\n$ ");
        QTest::qWait(200);
        QWidget *input = m_terminal()->focusProxy();
        QTest::keyClicks(input, "typed by the user");
        QTest::keyClick(input, Qt::Key_Return);
        QTest::qWait(300);
        auto p = owsterm({"send", "sent by the AI"});
        QVERIFY(finished(*p));
        access(ControlServer::Access::Confirm);
        auto q = owsterm({"send", "reboot"});
        QTRY_VERIFY(m_window->server()->pendingRequest());
        QTest::qWait(800);
        QVERIFY(m_window->grab().save(path));
        q->kill();
        QVERIFY(finished(*q));
    }
};

int main(int argc, char **argv)
{
    // Never touch the user's saved settings.
    QTemporaryDir config;
    qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
    QApplication app(argc, argv);
    app.setOrganizationName("OwSerialTermTest");
    app.setApplicationName("OwSerialTermTest");
    i18n::install(app);
    TestEndToEnd test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_endtoend.moc"
