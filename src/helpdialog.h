// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QDialog>

// Usage help, including a ready-made prompt that teaches an AI to use the port.
class HelpDialog : public QDialog
{
    Q_OBJECT
public:
    enum Page { Usage, AiPrompt };

    explicit HelpDialog(QWidget *parent = nullptr);
    void showPage(Page page);

    // owsterm is the full path of the command line client.
    static QString aiPrompt(const QString &owsterm);

private:
    class QTabWidget *m_tabs;
};
