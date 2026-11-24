#include "rdpcontroller.h"

#include <QProcess>
#include <QStandardPaths>

QString RdpController::Launch::endpoint() const
{
    return RdpController::formatEndpoint(host, port);
}

RdpController::Platform RdpController::currentPlatform()
{
#ifdef Q_OS_WIN
    return Platform::Windows;
#else
    return Platform::Linux;
#endif
}

QString RdpController::formatEndpoint(const QString &host, int port)
{
    QString normalized = host.trimmed();
    if (normalized.isEmpty()) {
        return QString();
    }
    const bool containsColon = normalized.contains(QLatin1Char(':'));
    if (containsColon && !normalized.startsWith(QLatin1Char('['))) {
        normalized = QStringLiteral("[%1]").arg(normalized);
    }
    return QStringLiteral("%1:%2").arg(normalized).arg(port);
}

RdpController::Client RdpController::chooseLinuxClient(bool xfreerdpAvailable,
                                                       bool remminaAvailable)
{
    if (xfreerdpAvailable) {
        return Client::LinuxXFreeRdp;
    }
    if (remminaAvailable) {
        return Client::LinuxRemmina;
    }
    return Client::None;
}

RdpController::Client RdpController::detectClient(Platform platform)
{
    if (platform == Platform::Windows) {
        return QStandardPaths::findExecutable(QStringLiteral("mstsc")).isEmpty()
            ? Client::None
            : Client::WindowsMstsc;
    }
    const bool xfreerdp = !QStandardPaths::findExecutable(
                               QStringLiteral("xfreerdp")).isEmpty();
    const bool remmina = !QStandardPaths::findExecutable(
                              QStringLiteral("remmina")).isEmpty();
    return chooseLinuxClient(xfreerdp, remmina);
}

RdpController::Launch RdpController::buildLaunch(Platform platform,
                                                 Client client,
                                                 const QString &host,
                                                 int port)
{
    Launch launch;
    launch.platform = platform;
    launch.client = client;
    launch.host = host.trimmed();
    launch.port = port;
    const QString endpoint = launch.endpoint();
    if (endpoint.isEmpty()) {
        return launch;
    }

    if (client == Client::WindowsMstsc) {
        launch.program = QStringLiteral("mstsc");
        launch.arguments = {QStringLiteral("/v:") + endpoint};
    } else if (client == Client::LinuxXFreeRdp) {
        launch.program = QStringLiteral("xfreerdp");
        launch.arguments = {QStringLiteral("/v:") + endpoint};
    } else if (client == Client::LinuxRemmina) {
        launch.program = QStringLiteral("remmina");
        launch.arguments = {
            QStringLiteral("-c"),
            QStringLiteral("rdp://") + endpoint,
        };
    }
    return launch;
}

RdpController::Launch RdpController::prepareForCurrentPlatform(
    const QString &host, int port, QString *errorMessage)
{
    if (errorMessage) {
        errorMessage->clear();
    }
    if (host.trimmed().isEmpty()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Для пользователя не задан RDP-хост.");
        }
        return Launch();
    }
    if (port < 1 || port > 65535) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Некорректный RDP-порт: %1.").arg(port);
        }
        return Launch();
    }

    const Platform platform = currentPlatform();
    const Client client = detectClient(platform);
    if (client == Client::None) {
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                "Системный RDP-клиент не найден. %1")
                .arg(clientInstallHint(platform));
        }
        return Launch();
    }
    return buildLaunch(platform, client, host, port);
}

bool RdpController::launch(const Launch &launch, QString *errorMessage)
{
    if (errorMessage) {
        errorMessage->clear();
    }
    if (!launch.isValid()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Команда RDP не сформирована.");
        }
        return false;
    }
    const QString executable =
        QStandardPaths::findExecutable(launch.program);
    if (executable.isEmpty()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("RDP-клиент «%1» не найден. %2")
                .arg(launch.program, clientInstallHint(launch.platform));
        }
        return false;
    }
    if (!QProcess::startDetached(executable, launch.arguments)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                "Не удалось запустить RDP-клиент «%1».").arg(launch.program);
        }
        return false;
    }
    return true;
}

QString RdpController::clientId(Client client)
{
    switch (client) {
    case Client::WindowsMstsc:
        return QStringLiteral("windows_mstsc");
    case Client::LinuxXFreeRdp:
        return QStringLiteral("linux_xfreerdp");
    case Client::LinuxRemmina:
        return QStringLiteral("linux_remmina");
    case Client::None:
        break;
    }
    return QString();
}

QString RdpController::clientDisplayName(Client client)
{
    switch (client) {
    case Client::WindowsMstsc:
        return QStringLiteral("mstsc (Windows)");
    case Client::LinuxXFreeRdp:
        return QStringLiteral("xfreerdp (Linux)");
    case Client::LinuxRemmina:
        return QStringLiteral("Remmina (Linux)");
    case Client::None:
        break;
    }
    return QStringLiteral("не найден");
}

QString RdpController::clientInstallHint(Platform platform)
{
    if (platform == Platform::Windows) {
        return QStringLiteral("mstsc входит в Windows; проверьте переменную PATH.");
    }
    return QStringLiteral(
        "Установите xfreerdp (пакет freerdp) или Remmina и повторите.");
}
