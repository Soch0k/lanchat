#pragma once

#include <QSettings>
#include <QString>

// Настройки клиента. Секреты (токены) здесь не хранятся.
class AppConfig
{
public:
    AppConfig();

    static QString defaultServerUrl();

    QString serverUrl() const;
    void setServerUrl(const QString &url);

    QString lastUsername() const;
    void setLastUsername(const QString &username);

    bool closeToTray() const;
    void setCloseToTray(bool enabled);

    // Автозапуск: запись в HKCU\...\Run (Windows) или
    // ~/.config/autostart/lanchat.desktop (Linux).
    bool autostartEnabled() const;
    bool setAutostartEnabled(bool enabled);

private:
    static bool applyAutostart(bool enabled);

    QSettings m_settings;
};
