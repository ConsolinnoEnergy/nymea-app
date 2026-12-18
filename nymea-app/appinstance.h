// Copyright (C) 2026 Consolinno Energy GmbH
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef APPINSTANCE_H
#define APPINSTANCE_H

#include <QObject>
#include <QString>

class QLocalServer;
class QLockFile;
class QWindow;

// Keeps regular app starts of a user to a single process. A second start asks the
// running instance to bring its window to the front and exits before it touches
// settings or log files. Support sessions (deep links) bypass this on purpose.
class AppInstance : public QObject
{
    Q_OBJECT
public:
    enum Role {
        // This process owns the instance lock
        RolePrimary,
        // Another instance is running and has been asked to show its window
        RoleSecondary,
        // Another instance holds the lock but can't be reached
        RoleUnreachable,
        // The lock could not be created, the process runs without a guard
        RoleUnguarded
    };
    Q_ENUM(Role)

    explicit AppInstance(QObject *parent = nullptr);
    ~AppInstance() override;

    // Must be called after the application and organisation names are set.
    Role acquire();
    Role role() const;
    void logStatus() const;

    static void activateWindow(QWindow *window, const QByteArray &activationToken = QByteArray());

    // Registers the running AppImage as handler for the scheme in the user's desktop
    // environment (Linux only, no-op outside of an AppImage).
    static void registerUrlSchemeHandler(const QString &scheme);
    // Quotes a path for the Exec key of a desktop entry
    static QString desktopEntryExecArgument(const QString &argument);

signals:
    void activationRequested(const QByteArray &activationToken);

private:
    static QString lockDirectory();
    QString serverName() const;
    bool startServer();
    bool notifyPrimary();

    QLockFile *m_lockFile = nullptr;
    QLocalServer *m_server = nullptr;
    Role m_role = RoleUnguarded;
    QString m_status;
};

#endif // APPINSTANCE_H
