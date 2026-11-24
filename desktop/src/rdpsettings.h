#pragma once

#include <QJsonObject>
#include <QString>

// Пользовательские настройки RDP-поддержки (opt-in). Пароли сюда не входят:
// клиент хранит только host/port/hostname и разрешение для администратора.
namespace RdpSettings {

struct Profile
{
    QString host;
    int port = 3389;
    bool enabled = false;
    QString hostname;
};

Profile profileFromUser(const QJsonObject &user);

QString machineHostname();
QString preferredLanAddress();
// Host по умолчанию: hostname машины, затем LAN-IP, затем 127.0.0.1.
QString defaultHost();
// Кнопка «Определить»: LAN-IP предпочтительнее hostname, потому что имя
// компьютера не всегда разрешается с машины администратора.
QString detectedHost();

bool validateHost(const QString &host, QString *error = nullptr);
bool validateHostname(const QString &hostname, QString *error = nullptr);
bool validateProfile(const Profile &profile, QString *error = nullptr);

QString statusText(const Profile &profile);

} // namespace RdpSettings
