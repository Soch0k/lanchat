#include "appconfig.h"
#include "mainwindow.h"

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHash>
#include <QLibraryInfo>
#include <QLocale>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTranslator>

#if QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
#error "Для modern desktop-клиента требуется Qt 6.8 или новее"
#endif

#ifndef APP_VERSION
#define APP_VERSION "0.1.0"
#endif

namespace {

// В минимальных Linux-окружениях/темах шрифт по умолчанию иногда не содержит
// кириллицу, и «ГБ», «·», «—» превращаются в квадраты или вопросительные знаки.
// Явно задаём семейство с поддержкой кириллицы и цепочку fallback.
void applyCyrillicUiFont()
{
    static const QStringList preferred{
        QStringLiteral("Noto Sans"),
        QStringLiteral("DejaVu Sans"),
        QStringLiteral("Liberation Sans"),
        QStringLiteral("Segoe UI"),
        QStringLiteral("Arial"),
    };
    const QStringList families = QFontDatabase::families();
    QString chosen;
    for (const QString &candidate : preferred) {
        if (families.contains(candidate)) {
            chosen = candidate;
            break;
        }
    }
    if (chosen.isEmpty()) {
        return;
    }

    QFont font = QApplication::font();
    QStringList fallback{chosen};
    for (const QString &candidate : preferred) {
        if (candidate != chosen && !fallback.contains(candidate)
            && families.contains(candidate)) {
            fallback.append(candidate);
        }
    }
    font.setFamilies(fallback);
    font.setStyleStrategy(QFont::PreferAntialias);
    QApplication::setFont(font);
}

} // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    QCoreApplication::setOrganizationName(QStringLiteral("LanChat"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("lanchat.local"));
    QCoreApplication::setApplicationName(QStringLiteral("LanChatModern"));
    QCoreApplication::setApplicationVersion(QStringLiteral(APP_VERSION));
    QGuiApplication::setApplicationDisplayName(QStringLiteral("LanChat"));
    QLocale::setDefault(QLocale(QLocale::Russian, QLocale::Russia));
    applyCyrillicUiFont();

    // Переводим стандартные кнопки/диалоги Qt на русский, если перевод установлен.
    QTranslator qtTranslator;
    if (qtTranslator.load(QStringLiteral("qtbase_ru"),
                          QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
        app.installTranslator(&qtTranslator);
    }

    // Single instance: второй запуск активирует окно уже работающего клиента.
    const QString instanceName =
        QStringLiteral("lanchat-modern-%1")
            .arg(static_cast<qulonglong>(qHash(QDir::homePath())));

    QLocalSocket probe;
    probe.connectToServer(instanceName);
    if (probe.waitForConnected(500)) {
        probe.write("SHOW\n");
        probe.flush();
        probe.waitForBytesWritten(500);
        return 0;
    }

    QLocalServer::removeServer(instanceName);
    QLocalServer localServer;
    if (!localServer.listen(instanceName)) {
        qWarning() << "Не удалось запустить single-instance сервер:"
                   << localServer.errorString();
    }

    AppConfig config;
    MainWindow window(&config);

    QObject::connect(&localServer, &QLocalServer::newConnection, &window,
                     [&localServer, &window]() {
                         while (QLocalSocket *client = localServer.nextPendingConnection()) {
                             client->readAll();
                             client->disconnectFromServer();
                             client->deleteLater();
                             window.showWindow();
                         }
                     });

    const bool startMinimized =
        QCoreApplication::arguments().contains(QStringLiteral("--minimized"))
        && window.trayAvailable();

    if (startMinimized) {
        window.showTrayStartupHint();
    } else {
        window.show();
    }

    return app.exec();
}
