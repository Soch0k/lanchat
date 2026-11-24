#pragma once

#include <QSettings>
#include <QString>

// Настройки клиента. Секреты (токены) здесь не хранятся.
class AppConfig
{
public:
    AppConfig();

    static QString defaultServerUrl();
    // Встроенный CA (QRC). При пустой настройке tls/caFile копируется в
    // AppConfigLocation/LanChat/ca.crt при первом запуске и возвращается путь.
    static QString bundledCaResource();
    QString ensureBundledCa();

    QString serverUrl() const;
    void setServerUrl(const QString &url);

    QString lastUsername() const;
    void setLastUsername(const QString &username);

    // TLS: путь к CA-сертификату (PEM/DER) и/или SHA-256 fingerprint leaf.
    // Оба параметра необязательны; проверка TLS не отключается.
    QString tlsCaFile() const;
    void setTlsCaFile(const QString &path);
    QString tlsFingerprint() const;
    void setTlsFingerprint(const QString &fingerprint);

    // Адрес сервера, к которому относится локальный кэш чатов.
    QString cacheServerUrl() const;
    void setCacheServerUrl(const QString &url);

    // Пользователь, которому принадлежит локальный кэш.
    QString cacheUserId() const;
    void setCacheUserId(const QString &userId);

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
