// SPDX-License-Identifier: GPL-3.0-or-later

/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *
*
* Copyright (C) 2013 - 2024, nymea GmbH
* Copyright (C) 2024 - 2025, chargebyte austria GmbH
*
* This file is part of nymea-app.
*
* nymea-app is free software: you can redistribute it and/or modify
* it under the terms of the GNU General Public License as published by
* the Free Software Foundation, either version 3 of the License, or
* (at your option) any later version.
*
* nymea-app is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
* General Public License for more details.
*
* You should have received a copy of the GNU General Public License
* along with nymea-app. If not, see <https://www.gnu.org/licenses/>.
*
* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * */

#ifndef SUPPORTSESSION_H
#define SUPPORTSESSION_H

#include <QDateTime>
#include <QScopedPointer>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVariantMap>

// A support session is a separate app process started through a deep link
// (<scheme>://connect?...). It runs isolated from the user's regular app
// instance: settings live in a temporary INI directory that is removed on
// exit, and logs go to a dedicated file that never rotates the regular logs.
class SupportSession
{
public:
    SupportSession();
    ~SupportSession();

    // Returns the first argument using the given scheme, or an empty string.
    static QString findDeepLink(const QStringList &arguments, const QString &scheme);

    static bool isActive();
    // The deep link that started this session, empty if not in a support session.
    static QString deepLink();

    // Redirects all default constructed QSettings (C++ and QML) to a temporary
    // directory and prepares the dedicated log file. Must be called after the
    // application and organisation names are set and before any QSettings access.
    bool begin(const QString &deepLink);

    // Writes the session header to the log. Call after AppLogController::instance().
    void logHeader() const;

    static QString logFileBaseName(const QString &applicationName, const QDateTime &startTime, qint64 pid);
    // Removes the oldest support logs so that at most keep files remain.
    static QStringList pruneLogs(const QString &logDirectory, const QString &applicationName, int keep);
    // User settings carried over into the session (look & feel and log levels only).
    static QVariantMap importedSettings(const QSettings &source);
    // Raises the given log level map so that connection diagnostics are always captured.
    static QVariantMap sessionLogLevels(const QVariantMap &userLevels);

private:
    void removeStaleSettingsDirectories() const;

    static bool s_active;
    static QString s_deepLink;

    QScopedPointer<QTemporaryDir> m_settingsDir;
    QString m_logFileBaseName;
    QDateTime m_startTime;
};

#endif // SUPPORTSESSION_H
