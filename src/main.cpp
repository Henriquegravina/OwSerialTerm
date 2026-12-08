// SPDX-License-Identifier: GPL-2.0-or-later
#include "i18n.h"
#include "ipc.h"
#include "mainwindow.h"

#include <QApplication>
#include <QIcon>
#include <QCommandLineParser>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("OwSerialTerm"));
    app.setApplicationName(QStringLiteral("OwSerialTerm"));
    app.setApplicationVersion(QStringLiteral(OWSERIAL_VERSION));
    app.setDesktopFileName(QStringLiteral("owserialterm"));
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("owserialterm"), QIcon(QStringLiteral(":/owserialterm.png"))));

    i18n::install(app);

    QCommandLineParser parser;
    parser.setApplicationDescription(QCoreApplication::translate("main", "Serial terminal shared between you and an AI."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("port"), QCoreApplication::translate("main", "Connect to this port on startup."),
                                 QStringLiteral("[port]"));
    const QCommandLineOption baud({QStringLiteral("b"), QStringLiteral("baud")}, QCoreApplication::translate("main", "Baud rate."),
                                  QStringLiteral("baud"));
    parser.addOption(baud);
    parser.process(app);

    MainWindow window;
    window.startServer(ipc::socketPath());
    window.show();
    if (!parser.positionalArguments().isEmpty())
        window.connectPort(parser.positionalArguments().first(), parser.value(baud).toInt());
    return app.exec();
}
