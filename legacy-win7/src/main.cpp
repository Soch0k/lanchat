#include "mainwindow.h"
#include "traycontroller.h"

#include <QtGlobal>

#if QT_VERSION < QT_VERSION_CHECK(5, 15, 0)
#  error "LanChat for Windows 7 requires Qt 5.15.19"
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0) && !defined(LANCHAT_QT6_SYNTAX_CHECK)
#  error "The legacy Windows 7 client must be built with Qt 5.15, not Qt 6"
#endif

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QLocale>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMessageBox>
#include <QSslSocket>

namespace {

QString singleInstanceKey()
{
    // QLocalServer on Windows uses a named pipe. Include a hash of the user's
    // profile path so two Windows sessions on the same PC do not collide.
    const QByteArray user = QDir::homePath().toUtf8();
    const QString suffix = QString::fromLatin1(
                QCryptographicHash::hash(user, QCryptographicHash::Sha256)
                .left(8).toHex());
    return QStringLiteral("LanChat-Win7-") + suffix;
}

bool sendActivationToRunningInstance(const QString &key)
{
    QLocalSocket socket;
    socket.connectToServer(key);
    if (!socket.waitForConnected(600))
        return false;

    socket.write("activate");
    socket.flush();
    socket.waitForBytesWritten(600);
    socket.disconnectFromServer();
    return true;
}

bool hasMinimizedArgument(int argc, char *argv[])
{
    for (int index = 1; index < argc; ++index) {
        if (QString::fromLocal8Bit(argv[index]) == QLatin1String("--minimized"))
            return true;
    }
    return false;
}

} // namespace

int main(int argc, char *argv[])
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    // Qt 5 high-DPI attributes; Qt 6 always scales and removed the opt-in.
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif

    QApplication application(argc, argv);

    QCoreApplication::setOrganizationName(QStringLiteral("LanChat"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("lanchat.local"));
    QCoreApplication::setApplicationName(QStringLiteral("LanChat Win7"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.2.0"));

    // The UI is Russian-only. QTextCodec is intentionally not used: Qt 6
    // removed it, source files are UTF-8 and all protocol strings are UTF-8.
    QLocale::setDefault(QLocale(QLocale::Russian, QLocale::Russia));

    QApplication::setQuitOnLastWindowClosed(false);
    QApplication::setWindowIcon(TrayController::applicationIcon());

    const QString instanceKey = singleInstanceKey();
    if (sendActivationToRunningInstance(instanceKey))
        return 0;

    // Remove a stale named pipe/socket left after a crash. On Windows this is
    // usually a no-op, but it keeps the Unix syntax-check build consistent.
    QLocalServer::removeServer(instanceKey);

    QLocalServer instanceServer;
    instanceServer.setSocketOptions(QLocalServer::UserAccessOption);
    if (!instanceServer.listen(instanceKey)) {
        QMessageBox::warning(
                    nullptr,
                    QStringLiteral("ЛанЧат"),
                    QStringLiteral("Не удалось создать канал для единственного экземпляра "
                                   "приложения.\n\n%1\n\nПриложение продолжит работу, но "
                                   "защита от второго запуска недоступна.")
                    .arg(instanceServer.errorString()));
    }

    if (!QSslSocket::supportsSsl()) {
        QMessageBox::critical(
                    nullptr,
                    QStringLiteral("ЛанЧат"),
                    QStringLiteral("Не удалось загрузить OpenSSL для Qt.\n\n"
                                   "Переустановите приложение или обратитесь к администратору. "
                                   "Без TLS вход на сервер невозможен."));
        return 1;
    }

    MainWindow window;
    QObject::connect(&instanceServer, &QLocalServer::newConnection, &window,
                     [&instanceServer, &window]() {
        while (QLocalSocket *socket = instanceServer.nextPendingConnection()) {
            socket->readAll();
            socket->disconnectFromServer();
            socket->deleteLater();
            window.showAndActivate();
        }
    });

    if (hasMinimizedArgument(argc, argv))
        window.startMinimized();
    else
        window.show();

    return application.exec();
}
