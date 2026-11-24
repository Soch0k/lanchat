#ifndef RDPCONTROLLER_H
#define RDPCONTROLLER_H

#include <QString>
#include <QStringList>

// Launches the system RDP client. Passwords are never stored or proxied; the
// application only forms the command line and starts the installed client.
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
        Platform platform;
        Client client;
        QString program;
        QStringList arguments;
        QString host;
        int port;

        Launch()
            : platform(Platform::Linux)
            , client(Client::None)
            , port(3389)
        {
        }

        bool isValid() const { return client != Client::None && !program.isEmpty(); }
        QString endpoint() const;
    };

    static Platform currentPlatform();
    static QString formatEndpoint(const QString &host, int port);
    static Client chooseLinuxClient(bool xfreerdpAvailable, bool remminaAvailable);
    static Client detectClient(Platform platform);
    static Launch buildLaunch(Platform platform, Client client,
                              const QString &host, int port);
    static Launch prepareForCurrentPlatform(const QString &host, int port,
                                            QString *errorMessage = nullptr);
    static bool launch(const Launch &launch, QString *errorMessage = nullptr);

    static QString clientId(Client client);
    static QString clientDisplayName(Client client);
    static QString clientInstallHint(Platform platform);
};

#endif // RDPCONTROLLER_H
