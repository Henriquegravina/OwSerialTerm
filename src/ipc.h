// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Shared by the GUI and the owsterm client: one JSON object per line over a local socket.
#include <QDir>
#include <QStandardPaths>
#include <QString>

namespace ipc {

inline constexpr int kApprovalTimeoutMs = 60000;
inline constexpr int kMaxWaitMs = 120000;
inline constexpr qsizetype kMaxRequestBytes = 256 * 1024;

inline QString socketPath()
{
    const QString env = qEnvironmentVariable("OWSERIAL_SOCKET");
    if (!env.isEmpty())
        return env;
    QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (dir.isEmpty())
        dir = QDir::tempPath();
    return dir + QStringLiteral("/owserialterm.sock");
}

} // namespace ipc
