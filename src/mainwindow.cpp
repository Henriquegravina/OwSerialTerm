// SPDX-License-Identifier: GPL-2.0-or-later
#include "mainwindow.h"
#include "helpdialog.h"
#include "i18n.h"
#include "terminalview.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QColorDialog>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFontDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QSerialPortInfo>
#include <QSettings>
#include <QStatusBar>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>

namespace {

// Refreshes the port list every time it is opened.
class PortCombo : public QComboBox
{
public:
    std::function<void()> aboutToShow;
    void showPopup() override
    {
        if (aboutToShow)
            aboutToShow();
        QComboBox::showPopup();
    }
};

QComboBox *combo(std::initializer_list<std::pair<QString, QVariant>> items)
{
    auto *box = new QComboBox;
    for (const auto &[text, value] : items)
        box->addItem(text, value);
    return box;
}

void selectData(QComboBox *box, const QVariant &value)
{
    const int i = box->findData(value);
    if (i >= 0)
        box->setCurrentIndex(i);
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent), m_session(new SerialSession(this)), m_server(new ControlServer(m_session, this))
{
    setWindowTitle(QStringLiteral("OwSerialTerm"));
    resize(1000, 640);
    m_clock.start();

    // Konsole's colour schemes use the same format as QTermWidget's.
    QTermWidget::addCustomColorSchemeDir(QStringLiteral("/usr/share/konsole"));
    m_terminal = new TerminalView;
    auto *central = new QWidget;
    auto *layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_terminal, 1);
    layout->addWidget(buildApprovalBar());
    setCentralWidget(central);
    setFocusProxy(m_terminal);

    buildToolBars();
    buildMenus();

    m_legend = new QLabel;
    m_status = new QLabel;
    m_api = new QLabel;
    statusBar()->addWidget(m_status, 1);
    statusBar()->addPermanentWidget(m_api);
    statusBar()->addPermanentWidget(m_legend);

    connect(m_terminal, &QTermWidget::sendData, this, &MainWindow::typed);
    connect(m_session, &SerialSession::sent, this, [this](const QByteArray &data, Origin origin) {
        m_terminal->display(m_colorizer.sent(data, origin, m_clock.elapsed()));
    });
    connect(m_session, &SerialSession::received, this, [this](const QByteArray &data) {
        QByteArray shown = data;
        if (m_implicitCr->isChecked())
            shown.replace("\n", "\r\n");
        m_terminal->display(m_colorizer.received(shown, m_clock.elapsed()));
    });
    connect(m_session, &SerialSession::stateChanged, this, &MainWindow::updateState);
    connect(m_session, &SerialSession::pinsChanged, this, &MainWindow::updatePins);
    m_server->setSettingsProvider([this] { return currentSettings(); });
    connect(m_server, &ControlServer::remoteControl, this, [this](const QString &text) {
        m_terminal->display(m_colorizer.notice("[" + text.toUtf8() + "]", Origin::Remote));
        statusBar()->showMessage(text, 4000);
    });
    connect(m_server, &ControlServer::pendingChanged, this, &MainWindow::updateApproval);
    connect(m_server, &ControlServer::remoteActivity, this, [this](const QString &text) {
        statusBar()->showMessage(text, 4000);
    });

    refreshPorts();
    loadSettings();
    updateState();
    updateLegend();
    m_terminal->setFocus();
}

MainWindow::~MainWindow()
{
    saveSettings();
    // Stop signals from reaching widgets that are being destroyed.
    m_session->disconnect(this);
    m_server->disconnect(this);
}

void MainWindow::buildToolBars()
{
    auto *bar = addToolBar(tr("Connection"));
    bar->setObjectName(QStringLiteral("connection"));
    bar->setMovable(false);

    auto *port = new PortCombo;
    port->aboutToShow = [this] { refreshPorts(); };
    m_port = port;
    m_port->setEditable(true);
    m_port->setInsertPolicy(QComboBox::NoInsert);
    m_port->setMinimumContentsLength(18);
    m_port->setToolTip(tr("Serial port (a typed path is also accepted)"));

    m_baud = new QComboBox;
    m_baud->setEditable(true);
    m_baud->setValidator(new QIntValidator(1, 20000000, m_baud));
    for (const int rate : {1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600, 1500000, 2000000})
        m_baud->addItem(QString::number(rate));
    m_baud->setCurrentText(QStringLiteral("115200"));

    m_dataBits = combo({{"5", QSerialPort::Data5}, {"6", QSerialPort::Data6}, {"7", QSerialPort::Data7}, {"8", QSerialPort::Data8}});
    selectData(m_dataBits, QSerialPort::Data8);
    m_parity = combo({{tr("None"), QSerialPort::NoParity}, {tr("Even"), QSerialPort::EvenParity}, {tr("Odd"), QSerialPort::OddParity},
                      {"Mark", QSerialPort::MarkParity}, {"Space", QSerialPort::SpaceParity}});
    m_stopBits = combo({{"1", QSerialPort::OneStop}, {tr("1.5"), QSerialPort::OneAndHalfStop}, {"2", QSerialPort::TwoStop}});
    m_flow = combo({{tr("None", "flow control"), QSerialPort::NoFlowControl}, {"RTS/CTS", QSerialPort::HardwareControl},
                    {"XON/XOFF", QSerialPort::SoftwareControl}});
    m_eol = combo({{"CR", QByteArray("\r")}, {"LF", QByteArray("\n")}, {"CR+LF", QByteArray("\r\n")}});
    m_backspace = combo({{"DEL (0x7F)", false}, {"BS (0x08)", true}});

    auto *panel = new QWidget;
    auto *form = new QFormLayout(panel);
    form->addRow(tr("Data bits"), m_dataBits);
    form->addRow(tr("Parity"), m_parity);
    form->addRow(tr("Stop bits"), m_stopBits);
    form->addRow(tr("Flow control"), m_flow);
    form->addRow(tr("Enter sends"), m_eol);
    form->addRow(tr("Backspace sends"), m_backspace);
    auto *menu = new QMenu(this);
    auto *action = new QWidgetAction(menu);
    action->setDefaultWidget(panel);
    menu->addAction(action);
    auto *options = new QToolButton;
    options->setText(tr("Options"));
    options->setPopupMode(QToolButton::InstantPopup);
    options->setMenu(menu);
    connect(m_eol, &QComboBox::currentIndexChanged, this, [this] { m_server->setDefaultEol(eol()); });

    m_connect = new QPushButton;
    connect(m_connect, &QPushButton::clicked, this, &MainWindow::toggleConnection);

    bar->addWidget(new QLabel(tr(" Port ")));
    bar->addWidget(m_port);
    bar->addWidget(new QLabel(tr(" Baud ")));
    bar->addWidget(m_baud);
    bar->addWidget(options);
    bar->addWidget(m_connect);

    addToolBarBreak();
    auto *view = addToolBar(tr("Session"));
    view->setObjectName(QStringLiteral("session"));
    view->setMovable(false);

    m_access = combo({{tr("Free"), int(ControlServer::Access::Free)},
                      {tr("Confirm each action"), int(ControlServer::Access::Confirm)},
                      {tr("Blocked"), int(ControlServer::Access::Blocked)}});
    selectData(m_access, int(ControlServer::Access::Confirm));
    m_access->setToolTip(tr("Controls what the AI and other programs may send or change in the connection. Reading is always allowed."));
    connect(m_access, &QComboBox::currentIndexChanged, this, [this] {
        m_server->setAccess(ControlServer::Access(m_access->currentData().toInt()));
    });

    m_echo = combo({{tr("Colour device echo"), int(EchoColorizer::Mode::DeviceEcho)},
                    {tr("Local echo"), int(EchoColorizer::Mode::LocalEcho)}});
    connect(m_echo, &QComboBox::currentIndexChanged, this, [this] {
        m_colorizer.setMode(EchoColorizer::Mode(m_echo->currentData().toInt()));
    });

    m_theme = new QComboBox;
    QStringList themes = QTermWidget::availableColorSchemes();
    themes.removeDuplicates();
    themes.sort(Qt::CaseInsensitive);
    m_theme->addItems(themes);
    connect(m_theme, &QComboBox::currentTextChanged, this, [this](const QString &name) {
        m_terminal->setColorScheme(name);
    });

    view->addWidget(new QLabel(tr(" AI access ")));
    view->addWidget(m_access);
    view->addWidget(new QLabel(tr("  Echo ")));
    view->addWidget(m_echo);
    view->addWidget(new QLabel(tr("  Theme ")));
    view->addWidget(m_theme);
}

void MainWindow::buildMenus()
{
    // Shortcuts use Ctrl+Shift so that Ctrl+letter keys reach the device.
    auto add = [this](QMenu *menu, const QString &text, const QKeySequence &key, auto slot) {
        QAction *a = menu->addAction(text);
        a->setShortcut(key);
        connect(a, &QAction::triggered, this, slot);
        return a;
    };

    QMenu *file = menuBar()->addMenu(tr("File"));
    add(file, tr("Save history…"), QKeySequence(QStringLiteral("Ctrl+Shift+S")), [this] { saveLog(); });
    add(file, tr("Quit"), QKeySequence(QStringLiteral("Ctrl+Shift+Q")), [this] { close(); });

    QMenu *edit = menuBar()->addMenu(tr("Edit"));
    QAction *copy = add(edit, tr("Copy"), QKeySequence(QStringLiteral("Ctrl+Shift+C")),
                        [this] { m_terminal->copyClipboard(); });
    QAction *paste = add(edit, tr("Paste"), QKeySequence(QStringLiteral("Ctrl+Shift+V")),
                         [this] { m_terminal->pasteClipboard(); });
    QAction *find = add(edit, tr("Find"), QKeySequence(QStringLiteral("Ctrl+Shift+F")),
                        [this] { m_terminal->toggleShowSearchBar(); });
    QAction *clear = add(edit, tr("Clear screen"), QKeySequence(QStringLiteral("Ctrl+Shift+K")),
                         [this] { m_terminal->clear(); });
    m_terminal->addActions({copy, paste, find, clear});
    m_terminal->setContextMenuPolicy(Qt::ActionsContextMenu);

    QMenu *look = menuBar()->addMenu(tr("Appearance"));
    add(look, tr("Font…"), {}, [this] {
        bool ok = false;
        const QFont font = QFontDialog::getFont(&ok, m_terminal->getTerminalFont(), this, QString(),
                                                QFontDialog::MonospacedFonts);
        if (ok)
            m_terminal->setTerminalFont(font);
    });
    add(look, tr("Larger font"), QKeySequence(QStringLiteral("Ctrl++")), [this] { m_terminal->zoomIn(); });
    add(look, tr("Smaller font"), QKeySequence(QStringLiteral("Ctrl+-")), [this] { m_terminal->zoomOut(); });
    look->addSeparator();
    add(look, tr("Colour of what you send…"), {}, [this] { chooseColor(Origin::User); });
    add(look, tr("Colour of what the AI sends…"), {}, [this] { chooseColor(Origin::Remote); });

    buildLanguageMenu(look->addMenu(tr("Language")));

    QMenu *device = menuBar()->addMenu(tr("Device"));
    m_implicitCr = device->addAction(tr("Treat received LF as CR+LF"));
    m_implicitCr->setCheckable(true);
    m_implicitCr->setChecked(true);
    m_reconnect = device->addAction(tr("Reconnect automatically"));
    m_reconnect->setCheckable(true);
    m_reconnect->setChecked(true);
    connect(m_reconnect, &QAction::toggled, m_session, &SerialSession::setAutoReconnect);
    device->addSeparator();
    m_dtr = device->addAction(QStringLiteral("DTR"));
    m_dtr->setCheckable(true);
    connect(m_dtr, &QAction::triggered, m_session, &SerialSession::setDtr);
    m_rts = device->addAction(QStringLiteral("RTS"));
    m_rts->setCheckable(true);
    connect(m_rts, &QAction::triggered, m_session, &SerialSession::setRts);
    add(device, tr("Send BREAK"), QKeySequence(QStringLiteral("Ctrl+Shift+B")),
        [this] { m_session->sendBreak(); });

    QMenu *help = menuBar()->addMenu(tr("Help"));
    add(help, tr("How to use"), QKeySequence(QStringLiteral("Ctrl+Shift+H")),
        [this] { showHelp(HelpDialog::Usage); });
    add(help, tr("Prompt for the AI…"), {}, [this] { showHelp(HelpDialog::AiPrompt); });
}

// Not modal: the terminal and the approval bar stay usable while it is open.
void MainWindow::showHelp(int page)
{
    if (!m_help)
        m_help = new HelpDialog(this);
    m_help->showPage(HelpDialog::Page(page));
}

void MainWindow::buildLanguageMenu(QMenu *menu)
{
    auto *group = new QActionGroup(menu);
    const QString saved = i18n::savedLanguage();
    QStringList codes{QString()};
    codes += i18n::availableLanguages();
    for (const QString &code : std::as_const(codes)) {
        QAction *action = menu->addAction(code.isEmpty() ? tr("System default") : i18n::displayName(code));
        action->setCheckable(true);
        action->setChecked(code == saved);
        group->addAction(action);
        connect(action, &QAction::triggered, this, [this, code] {
            if (code == i18n::savedLanguage())
                return;
            i18n::saveLanguage(code);
            // Applied on the next start, so that the open connection is not disturbed.
            auto *box = new QMessageBox(QMessageBox::Information, windowTitle(),
                                        tr("The new language will be used the next time you open OwSerialTerm."),
                                        QMessageBox::Ok, this);
            box->setAttribute(Qt::WA_DeleteOnClose);
            box->open();
        });
    }
}

QWidget *MainWindow::buildApprovalBar()
{
    m_approval = new QFrame;
    m_approval->setFrameShape(QFrame::StyledPanel);
    auto *layout = new QHBoxLayout(m_approval);
    m_approvalText = new QLabel;
    m_approvalText->setTextFormat(Qt::PlainText);
    m_approvalText->setWordWrap(true);
    m_approvalText->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_approve = new QPushButton(tr("Allow"));
    auto *deny = new QPushButton(tr("Deny"));
    // The buttons never take focus: typing in the terminal cannot approve anything.
    for (QPushButton *button : {m_approve, deny}) {
        button->setFocusPolicy(Qt::NoFocus);
        button->setAutoDefault(false);
    }
    connect(m_approve, &QPushButton::clicked, this, [this] { m_server->resolve(m_shown, true); });
    connect(deny, &QPushButton::clicked, this, [this] { m_server->resolve(m_shown, false); });
    layout->addWidget(m_approvalText, 1);
    layout->addWidget(m_approve);
    layout->addWidget(deny);
    m_approval->hide();
    return m_approval;
}

void MainWindow::updateApproval()
{
    RemoteRequest *request = m_server->pendingRequest();
    const bool changed = request != m_shown.data();
    m_shown = request;
    if (!request) {
        m_approval->hide();
        return;
    }
    QString text = request->description();
    if (m_server->pendingCount() > 1)
        text += tr("\n(+%1 queued)").arg(m_server->pendingCount() - 1);
    m_approvalText->setText(text);
    m_approval->show();
    if (changed) {
        // Avoid a double click approving the next request in the queue.
        m_approve->setEnabled(false);
        QTimer::singleShot(600, m_approve, [button = m_approve] { button->setEnabled(true); });
        QApplication::alert(this);
    }
}

void MainWindow::refreshPorts()
{
    const QString current = m_port->currentText();
    m_port->clear();
    const QList<QSerialPortInfo> ports = SerialSession::usablePorts();
    for (const QSerialPortInfo &info : ports)
        m_port->addItem(info.systemLocation());
    for (int i = 0; i < m_port->count(); ++i) {
        const QSerialPortInfo info(m_port->itemText(i).section('/', -1));
        m_port->setItemData(i, QStringLiteral("%1 %2").arg(info.manufacturer(), info.description()).trimmed(), Qt::ToolTipRole);
    }
    if (!current.isEmpty())
        m_port->setCurrentText(current);
}

SerialSettings MainWindow::currentSettings() const
{
    SerialSettings s;
    s.port = m_port->currentText().trimmed();
    s.baud = m_baud->currentText().toInt();
    s.dataBits = QSerialPort::DataBits(m_dataBits->currentData().toInt());
    s.parity = QSerialPort::Parity(m_parity->currentData().toInt());
    s.stopBits = QSerialPort::StopBits(m_stopBits->currentData().toInt());
    s.flow = QSerialPort::FlowControl(m_flow->currentData().toInt());
    return s;
}

bool MainWindow::connectPort(const QString &port, qint32 baud)
{
    m_port->setCurrentText(port);
    if (baud > 0)
        m_baud->setCurrentText(QString::number(baud));
    toggleConnection();
    return m_session->isOpen();
}

void MainWindow::toggleConnection()
{
    if (m_session->state() != SerialSession::State::Closed) {
        m_session->close();
        return;
    }
    const SerialSettings s = currentSettings();
    if (s.port.isEmpty() || s.baud <= 0) {
        statusBar()->showMessage(tr("Choose the port and the baud rate."), 4000);
        return;
    }
    if (!m_session->open(s)) {
        statusBar()->showMessage(
            tr("Could not open %1: %2").arg(s.port, m_session->errorString()), 8000);
    }
    m_terminal->setFocus();
}

void MainWindow::updateState()
{
    const SerialSession::State state = m_session->state();
    const bool closed = state == SerialSession::State::Closed;
    const bool open = state == SerialSession::State::Open;
    m_connect->setText(closed ? tr("Connect") : tr("Disconnect"));
    for (QWidget *w : std::initializer_list<QWidget *>{m_port, m_baud, m_dataBits, m_parity, m_stopBits, m_flow})
        w->setEnabled(closed);
    m_dtr->setEnabled(open);
    m_rts->setEnabled(open);
    if (!closed) {
        // The connection may have been opened by a client: show its settings.
        const SerialSettings &s = m_session->settings();
        m_port->setCurrentText(s.port);
        m_baud->setCurrentText(QString::number(s.baud));
        selectData(m_dataBits, int(s.dataBits));
        selectData(m_parity, int(s.parity));
        selectData(m_stopBits, int(s.stopBits));
        selectData(m_flow, int(s.flow));
    }
    if (open)
        m_colorizer.reset();
    updatePins();
    const QString port = m_session->settings().port;
    if (open)
        m_status->setText(tr("Connected to %1 @ %2").arg(port).arg(m_session->settings().baud));
    else if (closed)
        m_status->setText(tr("Disconnected"));
    else
        m_status->setText(tr("%1 unavailable, trying to reconnect…").arg(port));
}

void MainWindow::updateLegend()
{
    m_legend->setText(QStringLiteral("<span style='color:%1'>■ %2</span>&nbsp;&nbsp;"
                                     "<span style='color:%3'>■ %4</span>&nbsp;")
                          .arg(m_colorizer.color(Origin::User).name(), tr("You").toHtmlEscaped(),
                               m_colorizer.color(Origin::Remote).name(), tr("AI / others").toHtmlEscaped()));
}

void MainWindow::updatePins()
{
    m_dtr->setChecked(m_session->isOpen() && m_session->dtr());
    m_rts->setChecked(m_session->isOpen() && m_session->rts());
}

QByteArray MainWindow::eol() const
{
    return m_eol->currentData().toByteArray();
}

void MainWindow::typed(const char *data, int size)
{
    QByteArray bytes(data, size);
    bytes.replace("\r", eol());
    if (m_backspace->currentData().toBool())
        bytes.replace('\x7f', '\b');
    m_session->write(bytes, Origin::User);
}

void MainWindow::chooseColor(Origin origin)
{
    const QColor color = QColorDialog::getColor(m_colorizer.color(origin), this);
    if (color.isValid()) {
        m_colorizer.setColor(origin, color);
        updateLegend();
    }
}

void MainWindow::saveLog()
{
    const QString path = QFileDialog::getSaveFileName(this, tr("Save history"), QStringLiteral("serial.log"));
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, windowTitle(), file.errorString());
        return;
    }
    m_terminal->saveHistory(&file);
}

void MainWindow::startServer(const QString &socketPath)
{
    if (m_server->listen(socketPath)) {
        m_api->setText(tr("API active  "));
        m_api->setToolTip(socketPath);
    } else {
        m_api->setText(tr("API unavailable  "));
        m_api->setToolTip(m_server->errorString());
        statusBar()->showMessage(m_server->errorString(), 8000);
    }
}

void MainWindow::loadSettings()
{
    QSettings s;
    restoreGeometry(s.value("geometry").toByteArray());
    if (const QString port = s.value("port").toString(); !port.isEmpty())
        m_port->setCurrentText(port);
    m_baud->setCurrentText(s.value("baud", "115200").toString());
    selectData(m_dataBits, s.value("dataBits", int(QSerialPort::Data8)));
    selectData(m_parity, s.value("parity", int(QSerialPort::NoParity)));
    selectData(m_stopBits, s.value("stopBits", int(QSerialPort::OneStop)));
    selectData(m_flow, s.value("flow", int(QSerialPort::NoFlowControl)));
    m_eol->setCurrentIndex(s.value("eol", 0).toInt());
    m_backspace->setCurrentIndex(s.value("backspace", 0).toInt());
    m_echo->setCurrentIndex(s.value("echo", 0).toInt());
    // "Blocked" and "confirm" are remembered; so is "free", by the user's choice.
    selectData(m_access, s.value("access", int(ControlServer::Access::Confirm)));
    m_implicitCr->setChecked(s.value("implicitCr", true).toBool());
    m_reconnect->setChecked(s.value("reconnect", true).toBool());

    QString theme = s.value("theme", "BreezeModified").toString();
    if (m_theme->findText(theme) < 0)
        theme = m_theme->itemText(0);
    m_theme->setCurrentText(theme);
    m_terminal->setColorScheme(theme);

    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    if (s.contains("font"))
        font.fromString(s.value("font").toString());
    m_terminal->setTerminalFont(font);

    m_colorizer.setColor(Origin::User, QColor(s.value("userColor", m_colorizer.color(Origin::User).name()).toString()));
    m_colorizer.setColor(Origin::Remote, QColor(s.value("remoteColor", m_colorizer.color(Origin::Remote).name()).toString()));
}

void MainWindow::saveSettings() const
{
    QSettings s;
    s.setValue("geometry", saveGeometry());
    s.setValue("port", m_port->currentText());
    s.setValue("baud", m_baud->currentText());
    s.setValue("dataBits", m_dataBits->currentData());
    s.setValue("parity", m_parity->currentData());
    s.setValue("stopBits", m_stopBits->currentData());
    s.setValue("flow", m_flow->currentData());
    s.setValue("eol", m_eol->currentIndex());
    s.setValue("backspace", m_backspace->currentIndex());
    s.setValue("echo", m_echo->currentIndex());
    s.setValue("access", m_access->currentData());
    s.setValue("implicitCr", m_implicitCr->isChecked());
    s.setValue("reconnect", m_reconnect->isChecked());
    s.setValue("theme", m_theme->currentText());
    s.setValue("font", m_terminal->getTerminalFont().toString());
    s.setValue("userColor", m_colorizer.color(Origin::User).name());
    s.setValue("remoteColor", m_colorizer.color(Origin::Remote).name());
}
