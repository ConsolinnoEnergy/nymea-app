// Copyright (C) 2026 Consolinno Energy GmbH
// SPDX-License-Identifier: GPL-3.0-or-later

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

private:
    void removeStaleSettingsDirectories() const;

    static bool s_active;
    static QString s_deepLink;

    QScopedPointer<QTemporaryDir> m_settingsDir;
    QString m_logFileBaseName;
    QDateTime m_startTime;
};

#endif // SUPPORTSESSION_H
