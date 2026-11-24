#include "rdpsettings.h"

#include <QAbstractSocket>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QSysInfo>

namespace {

bool isPrivateIpv4(const QHostAddress &address)
{
    static const QHostAddress ten(QStringLiteral("10.0.0.0"));
    static const QHostAddress oneSeventyTwo(QStringLiteral("172.16.0.0"));
    static const QHostAddress oneNinetyTwo(QStringLiteral("192.168.0.0"));
    return address.isInSubnet(ten, 8)
        || address.isInSubnet(oneSeventyTwo, 12)
        || address.isInSubnet(oneNinetyTwo, 16);
}

} // namespace

namespace RdpSettings {

Profile profileFromUser(const QJsonObject &user)
{
    Profile profile;

    const QJsonValue hostValue = user.value(QStringLiteral("rdp_host"));
    if (hostValue.isString()) {
        profile.host = hostValue.toString().trimmed();
    }

    const QJsonValue portValue = user.value(QStringLiteral("rdp_port"));
    if (portValue.isDouble()) {
        const int port = portValue.toInt();
        if (port >= 1 && port <= 65535) {
            profile.port = port;
        }
    }

    profile.enabled = user.value(QStringLiteral("rdp_enabled")).toBool(false);

    const QJsonValue hostnameValue = user.value(QStringLiteral("hostname"));
    if (hostnameValue.isString()) {
        profile.hostname = hostnameValue.toString().trimmed();
    }

    return profile;
}

QString machineHostname()
{
    return QSysInfo::machineHostName().trimmed();
}

QString preferredLanAddress()
{
    QString fallback;
    const QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &interface : interfaces) {
        const auto flags = interface.flags();
        if (!(flags & QNetworkInterface::IsUp)
            || !(flags & QNetworkInterface::IsRunning)
            || (flags & QNetworkInterface::IsLoopBack)) {
            continue;
        }
        const QList<QNetworkAddressEntry> entries = interface.addressEntries();
        for (const QNetworkAddressEntry &entry : entries) {
            const QHostAddress address = entry.ip();
            if (address.protocol() != QAbstractSocket::IPv4Protocol
                || address.isNull() || address.isLoopback()
                || address.isLinkLocal()) {
                continue;
            }
            const QString text = address.toString();
            if (text.isEmpty()) {
                continue;
            }
            if (isPrivateIpv4(address)) {
                return text;
            }
            if (fallback.isEmpty()) {
                fallback = text;
            }
        }
    }
    return fallback;
}

QString defaultHost()
{
    const QString hostname = machineHostname();
    if (!hostname.isEmpty()) {
        return hostname;
    }
    const QString lanAddress = preferredLanAddress();
    if (!lanAddress.isEmpty()) {
        return lanAddress;
    }
    return QStringLiteral("127.0.0.1");
}

QString detectedHost()
{
    const QString lanAddress = preferredLanAddress();
    if (!lanAddress.isEmpty()) {
        return lanAddress;
    }
    const QString hostname = machineHostname();
    if (!hostname.isEmpty()) {
        return hostname;
    }
    return QStringLiteral("127.0.0.1");
}

bool validateHost(const QString &host, QString *error)
{
    const QString value = host.trimmed();
    if (value.isEmpty()) {
        if (error) {
            *error = QStringLiteral(
                "Укажите RDP-хост: имя компьютера или IP-адрес.");
        }
        return false;
    }
    if (value.size() > 255) {
        if (error) {
            *error = QStringLiteral(
                "RDP-хост не должен превышать 255 символов.");
        }
        return false;
    }
    if (value.contains(QStringLiteral("://"))
        || value.contains(QLatin1Char(' '))
        || value.contains(QLatin1Char('/'))
        || value.contains(QLatin1Char('\\'))
        || value.contains(QLatin1Char('?'))
        || value.contains(QLatin1Char('#'))
        || value.contains(QLatin1Char('@'))
        || value.contains(QLatin1Char('"'))
        || value.contains(QLatin1Char('\''))
        || value.contains(QLatin1Char('<'))
        || value.contains(QLatin1Char('>'))) {
        if (error) {
            *error = QStringLiteral(
                "Укажите только хост без схемы, пути, логина и порта. "
                "Порт вводится в отдельном поле.");
        }
        return false;
    }

    QString ipCandidate = value;
    if (ipCandidate.startsWith(QLatin1Char('['))
        && ipCandidate.endsWith(QLatin1Char(']'))) {
        ipCandidate = ipCandidate.mid(1, ipCandidate.size() - 2);
    }
    QHostAddress address;
    const bool isIp = address.setAddress(ipCandidate);
    if (!isIp && value.contains(QLatin1Char(':'))) {
        if (error) {
            *error = QStringLiteral(
                "Похоже, в хосте указан порт. Введите хост и порт отдельно.");
        }
        return false;
    }

    for (const QChar character : value) {
        if (character.unicode() < 0x20 || character.unicode() == 0x7f) {
            if (error) {
                *error = QStringLiteral(
                    "RDP-хост содержит недопустимые символы.");
            }
            return false;
        }
    }
    return true;
}

bool validateHostname(const QString &hostname, QString *error)
{
    const QString value = hostname.trimmed();
    if (value.isEmpty()) {
        return true;
    }
    if (value.size() > 255) {
        if (error) {
            *error = QStringLiteral(
                "Hostname не должен превышать 255 символов.");
        }
        return false;
    }
    for (const QChar character : value) {
        if (character.unicode() <= 0x20 || character.unicode() == 0x7f) {
            if (error) {
                *error = QStringLiteral(
                    "Hostname не должен содержать пробелы и управляющие "
                    "символы.");
            }
            return false;
        }
    }
    return true;
}

bool validateProfile(const Profile &profile, QString *error)
{
    const QString host = profile.host.trimmed();
    if (host.isEmpty() && profile.enabled) {
        if (error) {
            *error = QStringLiteral(
                "Нельзя разрешить RDP без хоста: укажите имя компьютера или "
                "IP-адрес.");
        }
        return false;
    }
    if (!host.isEmpty() && !validateHost(host, error)) {
        return false;
    }
    if (profile.port < 1 || profile.port > 65535) {
        if (error) {
            *error = QStringLiteral(
                "Порт RDP должен быть в диапазоне 1–65535.");
        }
        return false;
    }
    if (!validateHostname(profile.hostname, error)) {
        return false;
    }
    return true;
}

QString statusText(const Profile &profile)
{
    if (!profile.enabled) {
        return QStringLiteral(
            "Сейчас: RDP запрещён. Администратор не сможет подключиться.");
    }
    const QString endpoint = profile.host.isEmpty()
        ? QStringLiteral("хост не задан")
        : QStringLiteral("%1:%2").arg(profile.host).arg(profile.port);
    QString text = QStringLiteral("Сейчас: RDP разрешён — %1").arg(endpoint);
    if (!profile.hostname.isEmpty()) {
        text += QStringLiteral(", hostname %1").arg(profile.hostname);
    }
    text += QLatin1Char('.');
    return text;
}

} // namespace RdpSettings
