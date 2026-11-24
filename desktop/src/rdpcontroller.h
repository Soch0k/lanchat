#pragma once

#include <QString>
#include <QStringList>

// Запуск системного RDP-клиента. Пароли не хранятся и не передаются:
// приложение только формирует команду и вызывает установленный клиент.
// RDP-трафик идёт напрямую по LAN, не через сервер мессенджера.
class RdpController
{
public:
    enum class Platform {
        Windows,
        Linux,
    };

    enum class Client {
        None,
        WindowsMstsc,
        LinuxXFreeRdp,
        LinuxRemmina,
    };

    struct Launch
    {
        Platform platform = Platform::Linux;
        Client client = Client::None;
        QString program;
        QStringList arguments;
        QString host;
        int port = 3389;

        bool isValid() const { return client != Client::None && !program.isEmpty(); }
        QString endpoint() const;
    };

    static Platform currentPlatform();
    static QString formatEndpoint(const QString &host, int port);

    static Client chooseLinuxClient(bool xfreerdpAvailable,
                                     bool remminaAvailable);
    static Client detectClient(Platform platform);
    static Launch buildLaunch(Platform platform, Client client,
                              const QString &host, int port);
    // Проверяет хост/порт, находит клиент и возвращает готовую команду.
    // При ошибке возвращает Launch с client=None и заполняет errorMessage.
    static Launch prepareForCurrentPlatform(const QString &host, int port,
                                            QString *errorMessage = nullptr);
    static bool launch(const Launch &launch, QString *errorMessage = nullptr);

    static QString clientId(Client client);
    static QString clientDisplayName(Client client);
    static QString clientInstallHint(Platform platform);
};
