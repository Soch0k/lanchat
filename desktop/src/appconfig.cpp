#include "appconfig.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QStandardPaths>
#include <QtGlobal>

namespace {

QString quotedExecutable(const QString &path)
{
    QString escaped = path;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

} // namespace

AppConfig::AppConfig()
    : m_settings(QStringLiteral("LanChat"), QStringLiteral("LanChatModern"))
{
}

QString AppConfig::defaultServerUrl()
{
    return QStringLiteral("http://127.0.0.1:8080");
}

QString AppConfig::serverUrl() const
{
    return m_settings.value(QStringLiteral("server/url"), defaultServerUrl()).toString();
}

void AppConfig::setServerUrl(const QString &url)
{
    m_settings.setValue(QStringLiteral("server/url"), url);
    m_settings.sync();
}

QString AppConfig::lastUsername() const
{
    return m_settings.value(QStringLiteral("auth/lastUsername")).toString();
}

void AppConfig::setLastUsername(const QString &username)
{
    m_settings.setValue(QStringLiteral("auth/lastUsername"), username);
    m_settings.sync();
}

QString AppConfig::tlsCaFile() const
{
    return m_settings.value(QStringLiteral("tls/caFile")).toString();
}

void AppConfig::setTlsCaFile(const QString &path)
{
    m_settings.setValue(QStringLiteral("tls/caFile"), path);
    m_settings.sync();
}

QString AppConfig::tlsFingerprint() const
{
    return m_settings.value(QStringLiteral("tls/fingerprint")).toString();
}

void AppConfig::setTlsFingerprint(const QString &fingerprint)
{
    m_settings.setValue(QStringLiteral("tls/fingerprint"), fingerprint);
    m_settings.sync();
}

QString AppConfig::cacheServerUrl() const
{
    return m_settings.value(QStringLiteral("cache/serverUrl")).toString();
}

void AppConfig::setCacheServerUrl(const QString &url)
{
    m_settings.setValue(QStringLiteral("cache/serverUrl"), url);
    m_settings.sync();
}

QString AppConfig::cacheUserId() const
{
    return m_settings.value(QStringLiteral("cache/userId")).toString();
}

void AppConfig::setCacheUserId(const QString &userId)
{
    m_settings.setValue(QStringLiteral("cache/userId"), userId);
    m_settings.sync();
}

bool AppConfig::closeToTray() const
{
    return m_settings.value(QStringLiteral("ui/closeToTray"), true).toBool();
}

void AppConfig::setCloseToTray(bool enabled)
{
    m_settings.setValue(QStringLiteral("ui/closeToTray"), enabled);
    m_settings.sync();
}

bool AppConfig::autostartEnabled() const
{
    return m_settings.value(QStringLiteral("ui/autostart"), false).toBool();
}

bool AppConfig::setAutostartEnabled(bool enabled)
{
    if (!applyAutostart(enabled)) {
        return false;
    }

    m_settings.setValue(QStringLiteral("ui/autostart"), enabled);
    m_settings.sync();
    return true;
}

bool AppConfig::applyAutostart(bool enabled)
{
#if defined(Q_OS_WIN)
    QSettings runKey(
        QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run"),
        QSettings::NativeFormat);

    if (enabled) {
        const QString executable = QCoreApplication::applicationFilePath();
        if (executable.isEmpty()) {
            return false;
        }
        const QString command = quotedExecutable(QDir::toNativeSeparators(executable))
            + QStringLiteral(" --minimized");
        runKey.setValue(QStringLiteral("LanChatModern"), command);
    } else {
        runKey.remove(QStringLiteral("LanChatModern"));
    }

    runKey.sync();
    return runKey.status() == QSettings::NoError;

#elif defined(Q_OS_LINUX)
    QString configDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    if (configDir.isEmpty()) {
        configDir = QDir::homePath() + QStringLiteral("/.config");
    }

    const QString autostartDirPath = configDir + QStringLiteral("/autostart");
    const QString desktopFilePath = autostartDirPath + QStringLiteral("/lanchat.desktop");

    if (!enabled) {
        QFile file(desktopFilePath);
        if (!file.exists()) {
            return true;
        }
        return file.remove();
    }

    if (!QDir().mkpath(autostartDirPath)) {
        qWarning() << "Не удалось создать каталог автозапуска:" << autostartDirPath;
        return false;
    }

    // В AppImage QCoreApplication::applicationFilePath() указывает на точку
    // монтирования, которая исчезает после выхода. Используем путь к .AppImage.
    QString executable = qEnvironmentVariable("APPIMAGE");
    if (executable.isEmpty()) {
        executable = QCoreApplication::applicationFilePath();
    }
    if (executable.isEmpty()) {
        return false;
    }

    QString desktopEntry;
    desktopEntry += QStringLiteral("[Desktop Entry]\n");
    desktopEntry += QStringLiteral("Type=Application\n");
    desktopEntry += QStringLiteral("Name=LanChat\n");
    desktopEntry += QStringLiteral("Comment=Корпоративный мессенджер LanChat\n");
    desktopEntry += QStringLiteral("Exec=") + quotedExecutable(executable)
        + QStringLiteral(" --minimized\n");
    desktopEntry += QStringLiteral("Terminal=false\n");
    desktopEntry += QStringLiteral("X-GNOME-Autostart-enabled=true\n");

    QFile file(desktopFilePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        qWarning() << "Не удалось открыть файл автозапуска:" << desktopFilePath
                   << file.errorString();
        return false;
    }
    if (file.write(desktopEntry.toUtf8()) < 0) {
        qWarning() << "Не удалось записать файл автозапуска:" << desktopFilePath
                   << file.errorString();
        return false;
    }
    file.close();

    QFile::setPermissions(desktopFilePath,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner
                              | QFileDevice::ReadGroup | QFileDevice::ReadOther);
    return true;

#else
    Q_UNUSED(enabled)
    return false;
#endif
}
