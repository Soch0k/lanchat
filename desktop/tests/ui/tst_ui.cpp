#include "apiclient.h"
#include "appconfig.h"
#include "cache.h"
#include "chatpage.h"
#include "loginwidget.h"
#include "mainwindow.h"
#include "passworddialog.h"
#include "wsclient.h"

#include <QAction>
#include <QApplication>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>

class UiTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
    }

    void loginShowsOnlyCredentialsAndGear()
    {
        LoginWidget login(QStringLiteral("https://192.168.10.6:8443"),
                          QStringLiteral("admin"));
        auto *username = login.findChild<QLineEdit *>(
            QStringLiteral("loginUsername"));
        auto *password = login.findChild<QLineEdit *>(
            QStringLiteral("loginPassword"));
        auto *submit = login.findChild<QPushButton *>(
            QStringLiteral("loginSubmitButton"));
        auto *gear = login.findChild<QToolButton *>(
            QStringLiteral("loginSettingsButton"));
        QVERIFY(username);
        QVERIFY(password);
        QVERIFY(submit);
        QVERIFY(gear);
        QVERIFY(username->isVisibleTo(&login));
        QVERIFY(password->isVisibleTo(&login));
        QVERIFY(!login.findChild<QLineEdit *>(
            QStringLiteral("connectionServerUrl")));
        QVERIFY(!login.findChild<QLineEdit *>(
            QStringLiteral("connectionCaFile")));
        QCOMPARE(login.serverUrl(),
                 QStringLiteral("https://192.168.10.6:8443"));
        QCOMPARE(login.tlsCaFile(), QString());
    }

    void mainWindowMenuStructure()
    {
        AppConfig config;
        config.setTlsCaFile(QString());
        config.setServerUrl(AppConfig::defaultServerUrl());
        MainWindow window(&config);
        auto *chats = window.findChild<QAction *>(
            QStringLiteral("chatsPageAction"));
        QVERIFY(chats);
        QCOMPARE(chats->text(), QStringLiteral("Чаты"));
        QVERIFY(!chats->menu());

        auto *account = window.findChild<QMenu *>(
            QStringLiteral("accountMenu"));
        QVERIFY(account);
        QVERIFY(!window.menuBar()->actions().isEmpty());
        QCOMPARE(window.menuBar()->actions().last(), account->menuAction());
        QCOMPARE(account->title(), QStringLiteral("Файл"));
        QVERIFY(window.findChild<QAction *>(
            QStringLiteral("switchUserAction")));
        QVERIFY(window.findChild<QMenu *>(QStringLiteral("adminMenu")));
        QVERIFY(window.findChild<QAction *>(
            QStringLiteral("rdpSettingsAction")));

        auto *login = window.findChild<LoginWidget *>();
        QVERIFY(login);
        QVERIFY(login->findChild<QToolButton *>(
            QStringLiteral("loginSettingsButton")));
    }

    void forcePasswordDialogValidationAndFields()
    {
        ApiClient api;
        QCOMPARE(ForcePasswordDialog::validationError(
                     QStringLiteral("short"), QStringLiteral("short"),
                     QStringLiteral("11111111"))
                     .isEmpty(),
                 false);
        QVERIFY(ForcePasswordDialog::validationError(
                    QStringLiteral("new-password-1"),
                    QStringLiteral("new-password-2"),
                    QStringLiteral("11111111"))
                    .contains(QStringLiteral("не совпадают")));
        QVERIFY(ForcePasswordDialog::validationError(
                    QStringLiteral("1111111111"), QStringLiteral("1111111111"),
                    QStringLiteral("1111111111"))
                    .contains(QStringLiteral("отличаться")));
        QVERIFY(ForcePasswordDialog::validationError(
                    QStringLiteral("new-password-1"),
                    QStringLiteral("new-password-1"),
                    QStringLiteral("11111111"))
                    .isEmpty());

        ForcePasswordDialog known(&api, QStringLiteral("11111111"), true);
        QVERIFY(!known.findChild<QLineEdit *>(
            QStringLiteral("forceCurrentPassword")));
        QVERIFY(known.findChild<QLineEdit *>(
            QStringLiteral("forceNewPassword")));
        QVERIFY(known.findChild<QLineEdit *>(
            QStringLiteral("forceConfirmPassword")));

        ForcePasswordDialog unknown(&api, QString(), false);
        QVERIFY(unknown.findChild<QLineEdit *>(
            QStringLiteral("forceCurrentPassword")));
    }

    void chatSearchToggle()
    {
        ApiClient api;
        Cache cache;
        WsClient ws;
        ChatPage page(&api, &cache, &ws);
        QJsonObject user{
            {QStringLiteral("id"), QStringLiteral("user-1")},
            {QStringLiteral("username"), QStringLiteral("me")},
            {QStringLiteral("full_name"), QStringLiteral("Я")},
        };
        page.start(user);

        auto *heading = page.findChild<QPushButton *>(
            QStringLiteral("chatsHeading"));
        auto *search = page.findChild<QLineEdit *>(
            QStringLiteral("chatSearchEdit"));
        auto *searchButton = page.findChild<QPushButton *>(
            QStringLiteral("chatSearchButton"));
        QVERIFY(heading);
        QVERIFY(search);
        QVERIFY(searchButton);
        QVERIFY(search->isHidden());
        QTest::mouseClick(heading, Qt::LeftButton);
        QVERIFY(!search->isHidden());
        search->setText(QStringLiteral("Иван"));
        QTest::mouseClick(heading, Qt::LeftButton);
        QVERIFY(search->isHidden());
        QVERIFY(search->text().isEmpty());
        QTest::mouseClick(searchButton, Qt::LeftButton);
        QVERIFY(!search->isHidden());

        page.stop();
    }

    void defaultServerIsConfigured()
    {
        QCOMPARE(AppConfig::defaultServerUrl(),
                 QStringLiteral("https://192.168.10.6:8443"));
    }
};

QTEST_MAIN(UiTest)

#include "tst_ui.moc"
