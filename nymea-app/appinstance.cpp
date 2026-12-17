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

#include "appinstance.h"

#include "logging.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>
#include <QWindow>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#undef interface
#endif

NYMEA_LOGGING_CATEGORY(dcAppInstance, "AppInstance")

namespace {

const QByteArray activateCommand = "activate";
const int connectAttempts = 10;
const int connectTimeoutMs = 200;
const int replyTimeoutMs = 1000;

}

AppInstance::AppInstance(QObject *parent) : QObject(parent)
{
}

AppInstance::~AppInstance()
{
    if (m_server) {
        m_server->close();
    }
    if (m_lockFile) {
        m_lockFile->unlock();
        delete m_lockFile;
    }
}

AppInstance::Role AppInstance::acquire()
{
    const QString directory = lockDirectory();
    if (!QDir().mkpath(directory)) {
        m_status = QString("Cannot create lock directory %1, running without single instance guard").arg(directory);
        m_role = RoleUnguarded;
        return m_role;
    }

    m_lockFile = new QLockFile(directory + '/' + QCoreApplication::applicationName() + ".lock");
    // Only consider the lock stale if the owning process is gone, never because of its age
    m_lockFile->setStaleLockTime(0);
    if (m_lockFile->tryLock(0)) {
        if (startServer()) {
            m_status = QString("Primary instance, listening on %1").arg(m_server->fullServerName());
        } else {
            m_status = QString("Primary instance, but activation requests are unavailable: %1").arg(m_server->errorString());
        }
        m_role = RolePrimary;
        return m_role;
    }

    if (m_lockFile->error() != QLockFile::LockFailedError) {
        m_status = QString("Cannot create lock file %1 (error %2), running without single instance guard")
                       .arg(m_lockFile->fileName()).arg(m_lockFile->error());
        m_role = RoleUnguarded;
        return m_role;
    }

    m_role = notifyPrimary() ? RoleSecondary : RoleUnreachable;
    return m_role;
}

AppInstance::Role AppInstance::role() const
{
    return m_role;
}

void AppInstance::logStatus() const
{
    if (m_role == RolePrimary) {
        qCInfo(dcAppInstance()).noquote() << m_status;
    } else {
        qCWarning(dcAppInstance()).noquote() << m_status;
    }
}

void AppInstance::activateWindow(QWindow *window, const QByteArray &activationToken)
{
    if (!window) {
        return;
    }
    // Qt's Wayland backend reads the token handed over by the launching process from the environment
    if (!activationToken.isEmpty()) {
        qputenv("XDG_ACTIVATION_TOKEN", activationToken);
    }
    if (window->windowStates() & Qt::WindowMinimized) {
        window->setWindowStates(window->windowStates() & ~Qt::WindowMinimized);
    }
    if (!window->isVisible()) {
        window->setVisible(true);
    }
    window->raise();
    window->requestActivate();
}

QString AppInstance::lockDirectory()
{
#ifdef Q_OS_WIN
    // Per user (and per package when running as MSIX)
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
#else
    // XDG_RUNTIME_DIR: per user, cleared on logout/reboot
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
#endif
}

QString AppInstance::serverName() const
{
#ifdef Q_OS_WIN
    // Named pipes share one global namespace: derive a per user name from the per user lock directory
    const QByteArray userHash = QCryptographicHash::hash(lockDirectory().toLower().toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
    return QCoreApplication::applicationName() + "-instance-" + QString::fromLatin1(userHash);
#else
    // A full path keeps the socket in the user's private runtime directory instead of the shared /tmp
    return lockDirectory() + '/' + QCoreApplication::applicationName() + ".instance";
#endif
}

bool AppInstance::startServer()
{
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    // We hold the lock, so an existing socket file can only be left over from a crashed instance
    QLocalServer::removeServer(serverName());
    if (!m_server->listen(serverName())) {
        return false;
    }

    connect(m_server, &QLocalServer::newConnection, this, [this]() {
        while (QLocalSocket *socket = m_server->nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QLocalSocket::deleteLater);
            // The pid allows the other process to pass its foreground rights to us (Windows)
            socket->write(QByteArray::number(QCoreApplication::applicationPid()) + '\n');
            connect(socket, &QLocalSocket::readyRead, socket, [this, socket]() {
                while (socket->canReadLine()) {
                    const QByteArray line = socket->readLine().trimmed();
                    const QList<QByteArray> parts = line.split(' ');
                    if (parts.value(0) != activateCommand) {
                        qCWarning(dcAppInstance()) << "Ignoring unknown request from another instance";
                        continue;
                    }
                    qCInfo(dcAppInstance()) << "Activation requested by process" << parts.value(1).toLongLong();
                    emit activationRequested(parts.value(2));
                }
            });
        }
    });
    return true;
}

bool AppInstance::notifyPrimary()
{
    QLocalSocket socket;
    // The primary may still be between taking the lock and listening
    for (int i = 0; i < connectAttempts; i++) {
        socket.connectToServer(serverName());
        if (socket.waitForConnected(connectTimeoutMs)) {
            break;
        }
        QThread::msleep(100);
    }
    if (socket.state() != QLocalSocket::ConnectedState) {
        m_status = QString("Another instance holds %1 but doesn't respond on %2: %3")
                       .arg(m_lockFile->fileName(), serverName(), socket.errorString());
        return false;
    }

    if (socket.canReadLine() || socket.waitForReadyRead(replyTimeoutMs)) {
        const qint64 primaryPid = socket.readLine().trimmed().toLongLong();
#ifdef Q_OS_WIN
        // Only the process the user just started may grant foreground activation
        if (primaryPid > 0) {
            AllowSetForegroundWindow(static_cast<DWORD>(primaryPid));
        }
#endif
        m_status = QString("Another instance is running (pid %1), asked it to show its window").arg(primaryPid);
    } else {
        m_status = "Another instance is running, asked it to show its window";
    }

    QByteArray request = activateCommand + ' ' + QByteArray::number(QCoreApplication::applicationPid());
    const QByteArray activationToken = qgetenv("XDG_ACTIVATION_TOKEN");
    if (!activationToken.isEmpty() && !activationToken.contains(' ') && !activationToken.contains('\n')) {
        request += ' ' + activationToken;
    }
    socket.write(request + '\n');
    socket.waitForBytesWritten(replyTimeoutMs);
    socket.disconnectFromServer();
    return true;
}

QString AppInstance::desktopEntryExecArgument(const QString &argument)
{
    // Desktop Entry Specification, "The Exec key": quote the argument and escape the reserved
    // characters, then escape backslashes again for the string value and double percent signs.
    QString quoted = argument;
    quoted.replace('\\', "\\\\");
    quoted.replace('"', "\\\"");
    quoted.replace('`', "\\`");
    quoted.replace('$', "\\$");
    quoted = '"' + quoted + '"';
    quoted.replace('\\', "\\\\");
    quoted.replace('%', "%%");
    return quoted;
}

void AppInstance::registerUrlSchemeHandler(const QString &scheme)
{
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (scheme.isEmpty()) {
        return;
    }
    const QString appImage = qEnvironmentVariable("APPIMAGE");
    if (appImage.isEmpty()) {
        qCInfo(dcAppInstance()) << "Not running from an AppImage, not registering the" << scheme << "URL scheme";
        return;
    }
    if (appImage.contains('\n') || appImage.contains('\r')) {
        qCWarning(dcAppInstance()) << "AppImage path contains line breaks, not registering the" << scheme << "URL scheme";
        return;
    }

    const QString mimeType = "x-scheme-handler/" + scheme;
    const QString desktopFileName = QCoreApplication::applicationName() + "-url-handler.desktop";
    const QString directory = QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation);
    const QString desktopFilePath = directory + '/' + desktopFileName;

    const QByteArray content = QString(
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=%1\n"
        "Exec=%2 %u\n"
        "Icon=%3\n"
        "Terminal=false\n"
        "NoDisplay=true\n"
        "MimeType=%4;\n")
        .arg(QCoreApplication::applicationName(), desktopEntryExecArgument(appImage), QCoreApplication::applicationName(), mimeType)
        .toUtf8();

    QFile desktopFile(desktopFilePath);
    bool changed = true;
    if (desktopFile.open(QFile::ReadOnly)) {
        changed = desktopFile.readAll() != content;
        desktopFile.close();
    }
    if (changed) {
        if (!QDir().mkpath(directory) || !desktopFile.open(QFile::WriteOnly | QFile::Truncate) || desktopFile.write(content) != content.size()) {
            qCWarning(dcAppInstance()) << "Cannot write URL scheme handler" << desktopFilePath << desktopFile.errorString();
            return;
        }
        desktopFile.close();
        qCInfo(dcAppInstance()) << "Registered" << appImage << "as handler for" << mimeType << "in" << desktopFilePath;
        QProcess::startDetached("update-desktop-database", {directory});
    }

    // Make it the default handler unless it already is (best effort, asynchronous)
    QProcess *query = new QProcess(qApp);
    connect(query, &QProcess::errorOccurred, query, [query, mimeType](QProcess::ProcessError error) {
        qCWarning(dcAppInstance()) << "Cannot query the default handler for" << mimeType << error << query->errorString();
        query->deleteLater();
    });
    connect(query, &QProcess::finished, query, [query, mimeType, desktopFileName]() {
        query->deleteLater();
        const QString current = QString::fromUtf8(query->readAllStandardOutput()).trimmed();
        if (current == desktopFileName) {
            qCInfo(dcAppInstance()) << "Default handler for" << mimeType << "is up to date";
            return;
        }
        qCInfo(dcAppInstance()) << "Setting default handler for" << mimeType << "to" << desktopFileName << "(was" << current << ")";
        QProcess *setDefault = new QProcess(qApp);
        connect(setDefault, &QProcess::errorOccurred, setDefault, [setDefault, mimeType](QProcess::ProcessError error) {
            qCWarning(dcAppInstance()) << "Cannot set the default handler for" << mimeType << error << setDefault->errorString();
            setDefault->deleteLater();
        });
        connect(setDefault, &QProcess::finished, setDefault, [setDefault, mimeType](int exitCode) {
            if (exitCode != 0) {
                qCWarning(dcAppInstance()) << "xdg-mime failed to set the default handler for" << mimeType << "exit code" << exitCode;
            }
            setDefault->deleteLater();
        });
        setDefault->start("xdg-mime", {"default", desktopFileName, mimeType});
    });
    query->start("xdg-mime", {"query", "default", mimeType});
#else
    Q_UNUSED(scheme)
#endif
}
