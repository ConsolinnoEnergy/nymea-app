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

#include "supportsession.h"

#include "applogcontroller.h"
#include "config.h"
#include "logging.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSslSocket>
#include <QSysInfo>
#include <QUrl>

NYMEA_LOGGING_CATEGORY(dcSupportSession, "SupportSession")

namespace {

const int maxSupportLogs = 10;
const int staleSettingsDirectoryDays = 7;

// Keys without a group belong to the global QML Settings in Nymea.qml or to the StyleController.
const QStringList importedKeys = {
    "style",
    "units",
    "graphStyle",
    "viewMode",
    "windowWidth",
    "windowHeight",
    "shownPopups/shownVersions",
};

const QStringList sessionInfoCategories = {
    "Application",
    "AppInstance",
    "SupportSession",
    "DirectConnect",
    "NymeaConnection",
    "TunnelProxyRemoteConnection",
    "JsonRpc",
};

QString settingsDirectoryPrefix()
{
    return QCoreApplication::applicationName() + "-support-";
}

}

bool SupportSession::s_active = false;
QString SupportSession::s_deepLink;

SupportSession::SupportSession()
{
}

SupportSession::~SupportSession()
{
    if (s_active) {
        qCInfo(dcSupportSession()) << "Support session ended, removing temporary settings";
    }
}

QString SupportSession::findDeepLink(const QStringList &arguments, const QString &scheme)
{
    if (scheme.isEmpty()) {
        return QString();
    }
    const QString prefix = scheme + ':';
    // Skip the program name
    for (int i = 1; i < arguments.count(); i++) {
        if (arguments.at(i).startsWith(prefix, Qt::CaseInsensitive)) {
            return arguments.at(i);
        }
    }
    return QString();
}

bool SupportSession::isActive()
{
    return s_active;
}

QString SupportSession::deepLink()
{
    return s_deepLink;
}

bool SupportSession::begin(const QString &deepLink)
{
    m_startTime = QDateTime::currentDateTime();

    QVariantMap imported;
    QVariantMap userLogLevels;
    {
        // Read only access to the user's regular settings, nothing is written back.
        QSettings userSettings;
        imported = importedSettings(userSettings);
        userSettings.beginGroup("LoggingLevels");
        foreach (const QString &category, userSettings.childKeys()) {
            userLogLevels.insert(category, userSettings.value(category));
        }
        userSettings.endGroup();
    }

    removeStaleSettingsDirectories();

    m_settingsDir.reset(new QTemporaryDir(QDir::tempPath() + '/' + settingsDirectoryPrefix() + "XXXXXX"));
    if (!m_settingsDir->isValid()) {
        qCCritical(dcSupportSession()) << "Cannot create temporary settings directory:" << m_settingsDir->errorString();
        m_settingsDir.reset();
        return false;
    }

    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir->path());
    QSettings::setDefaultFormat(QSettings::IniFormat);

    {
        QSettings sessionSettings;
        for (auto it = imported.constBegin(); it != imported.constEnd(); ++it) {
            sessionSettings.setValue(it.key(), it.value());
        }
        // A support session always writes a log file, independent of the user's choice
        sessionSettings.setValue("AppLoggingEnabled", true);
        const QVariantMap levels = sessionLogLevels(userLogLevels);
        sessionSettings.beginGroup("LoggingLevels");
        for (auto it = levels.constBegin(); it != levels.constEnd(); ++it) {
            sessionSettings.setValue(it.key(), it.value());
        }
        sessionSettings.endGroup();
        sessionSettings.sync();
        if (sessionSettings.status() != QSettings::NoError) {
            qCCritical(dcSupportSession()) << "Cannot write temporary settings to" << sessionSettings.fileName();
            return false;
        }
    }

    pruneLogs(AppLogController::logDirectory(), QCoreApplication::applicationName(), maxSupportLogs - 1);
    m_logFileBaseName = logFileBaseName(QCoreApplication::applicationName(), m_startTime, QCoreApplication::applicationPid());
    AppLogController::setLogFileBaseName(m_logFileBaseName);

    s_active = true;
    s_deepLink = deepLink;
    return true;
}

void SupportSession::logHeader() const
{
    const QUrl url(s_deepLink);
    qCInfo(dcSupportSession()) << "=== SUPPORT SESSION ===";
    qCInfo(dcSupportSession()) << "Started at" << m_startTime.toString(Qt::ISODateWithMs) << "pid" << QCoreApplication::applicationPid();
    // Never log the query: it carries the single use handoff code
    qCInfo(dcSupportSession()).noquote() << "Deep link:" << url.scheme() + "://" + url.host() + url.path() + (url.hasQuery() ? "?<redacted>" : "");
    qCInfo(dcSupportSession()) << "App version:" << APP_VERSION << "revision:" << APP_REVISION;
    qCInfo(dcSupportSession()) << "OS:" << QSysInfo::prettyProductName() << QSysInfo::kernelVersion() << QSysInfo::currentCpuArchitecture();
    qCInfo(dcSupportSession()) << "Qt:" << qVersion() << "built with" << QT_VERSION_STR;
    qCInfo(dcSupportSession()) << "TLS backend:" << QSslSocket::activeBackend() << QSslSocket::sslLibraryVersionString();
    qCInfo(dcSupportSession()) << "Isolated settings:" << QSettings().fileName();
    qCInfo(dcSupportSession()) << "Log file:" << AppLogController::instance()->currentLogFile();
}

QString SupportSession::logFileBaseName(const QString &applicationName, const QDateTime &startTime, qint64 pid)
{
    return QString("%1-support-%2-%3").arg(applicationName, startTime.toString("yyyyMMdd-hhmmss")).arg(pid);
}

QStringList SupportSession::pruneLogs(const QString &logDirectory, const QString &applicationName, int keep)
{
    QStringList removed;
    QDir dir(logDirectory);
    // Newest first
    const QFileInfoList logs = dir.entryInfoList({applicationName + "-support-*.log"}, QDir::Files, QDir::Time);
    for (int i = qMax(0, keep); i < logs.count(); i++) {
        if (QFile::remove(logs.at(i).absoluteFilePath())) {
            removed.append(logs.at(i).fileName());
        }
    }
    return removed;
}

QVariantMap SupportSession::importedSettings(const QSettings &source)
{
    QVariantMap result;
    foreach (const QString &key, importedKeys) {
        if (source.contains(key)) {
            result.insert(key, source.value(key));
        }
    }
    return result;
}

QVariantMap SupportSession::sessionLogLevels(const QVariantMap &userLevels)
{
    QVariantMap result = userLevels;
    foreach (const QString &category, sessionInfoCategories) {
        bool ok = false;
        const int level = result.value(category).toInt(&ok);
        if (!ok || level < AppLogController::LogLevelInfo) {
            result.insert(category, AppLogController::LogLevelInfo);
        }
    }
    return result;
}

void SupportSession::removeStaleSettingsDirectories() const
{
    // Left behind if a session crashed. A support session never runs for days, so old ones are unused.
    const QDateTime limit = QDateTime::currentDateTime().addDays(-staleSettingsDirectoryDays);
    QDir tempDir(QDir::tempPath());
    foreach (const QFileInfo &entry, tempDir.entryInfoList({settingsDirectoryPrefix() + "*"}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (entry.lastModified() < limit) {
            QDir(entry.absoluteFilePath()).removeRecursively();
        }
    }
}
