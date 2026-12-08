// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "controlserver.h"

#include <QElapsedTimer>
#include <QMainWindow>
#include <QPointer>

class QAction;
class QCheckBox;
class QComboBox;
class QFrame;
class HelpDialog;
class QLabel;
class QPushButton;
class TerminalView;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Start the local API used by owsterm.
    void startServer(const QString &socketPath);
    bool connectPort(const QString &port, qint32 baud);

    SerialSession *session() { return m_session; }
    ControlServer *server() { return m_server; }
    TerminalView *terminal() { return m_terminal; }

private:
    void buildToolBars();
    void buildMenus();
    void buildLanguageMenu(class QMenu *menu);
    QWidget *buildApprovalBar();
    void refreshPorts();
    void toggleConnection();
    SerialSettings currentSettings() const;
    void updateState();
    void updatePins();
    void updateApproval();
    void updateLegend();
    void typed(const char *data, int size);
    void chooseColor(Origin origin);
    void saveLog();
    void showHelp(int page);
    void loadSettings();
    void saveSettings() const;
    QByteArray eol() const;

    SerialSession *m_session;
    ControlServer *m_server;
    TerminalView *m_terminal = nullptr;
    EchoColorizer m_colorizer;
    QElapsedTimer m_clock;

    QComboBox *m_port, *m_baud, *m_echo, *m_access, *m_theme;
    QComboBox *m_dataBits, *m_parity, *m_stopBits, *m_flow, *m_eol, *m_backspace;
    QPushButton *m_connect;
    QAction *m_implicitCr, *m_reconnect, *m_dtr, *m_rts;
    QLabel *m_status, *m_api, *m_legend;
    QFrame *m_approval;
    QLabel *m_approvalText;
    QPushButton *m_approve;
    QPointer<RemoteRequest> m_shown;
    HelpDialog *m_help = nullptr;
};
