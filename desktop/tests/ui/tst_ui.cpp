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
#include <QCoreApplication>
#include <QEvent>
#include <QFrame>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>

namespace {

QJsonObject testUserJson()
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("user-1")},
        {QStringLiteral("username"), QStringLiteral("me")},
        {QStringLiteral("full_name"), QStringLiteral("Я")},
    };
}

QJsonObject testMessageJson(const QString &chatId, int index)
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("msg-%1").arg(index)},
        {QStringLiteral("chat_id"), chatId},
        {QStringLiteral("seq"), index},
        {QStringLiteral("sender_id"), QStringLiteral("user-2")},
        {QStringLiteral("type"), QStringLiteral("text")},
        {QStringLiteral("text"), QStringLiteral("message %1").arg(index)},
        {QStringLiteral("created_at"),
         QStringLiteral("2026-01-01T00:00:%1Z")
             .arg(index, 2, 10, QLatin1Char('0'))},
    };
}

QJsonObject testMessageEventJson(const QString &chatId, int index)
{
    return QJsonObject{
        {QStringLiteral("message"), testMessageJson(chatId, index)},
    };
}

QJsonObject testHistoryPrunedJson(const QString &chatId, int count)
{
    return QJsonObject{
        {QStringLiteral("chat_id"), chatId},
        {QStringLiteral("count"), count},
        {QStringLiteral("year"), 2026},
    };
}

void flushDeferredDeletes()
{
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

int bubbleCount(ChatPage &page)
{
    return page.findChildren<QFrame *>(QStringLiteral("bubble")).size();
}

} // namespace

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

    void historyPrunedKeepsTenMessagesInOpenChat()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        Cache cache;
        QVERIFY2(cache.open(directory.filePath(QStringLiteral("ui-prune.sqlite"))),
                 qPrintable(cache.lastError()));

        ApiClient api;
        WsClient ws;
        ChatPage page(&api, &cache, &ws);
        page.start(testUserJson());

        ws.eventReceived(
            QStringLiteral("chat.created"), 1,
            QJsonObject{
                {QStringLiteral("chat"),
                 QJsonObject{
                     {QStringLiteral("id"), QStringLiteral("chat-1")},
                     {QStringLiteral("type"), QStringLiteral("direct")},
                     {QStringLiteral("title"), QStringLiteral("Тест")},
                 }},
            },
            QString());
        for (int index = 1; index <= 15; ++index) {
            ws.eventReceived(
                QStringLiteral("message.created"), index + 1,
                testMessageEventJson(QStringLiteral("chat-1"), index),
                QString());
        }
        flushDeferredDeletes();

        QCOMPARE(cache.loadMessages(QStringLiteral("chat-1")).size(), 15);
        QCOMPARE(bubbleCount(page), 15);

        ws.eventReceived(QStringLiteral("history.pruned"), 17,
                         testHistoryPrunedJson(QStringLiteral("chat-1"), 5),
                         QString());
        flushDeferredDeletes();

        const QVector<Message> remaining =
            cache.loadMessages(QStringLiteral("chat-1"));
        QCOMPARE(remaining.size(), 10);
        QCOMPARE(remaining.first().seq, qint64(6));
        QCOMPARE(remaining.last().seq, qint64(15));
        QCOMPARE(bubbleCount(page), 10);

        page.stop();
    }

    void historyPrunedFromSyncPrunesClosedChatAndUpdatesPreview()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        Cache cache;
        QVERIFY2(cache.open(directory.filePath(
                     QStringLiteral("ui-prune-sync.sqlite"))),
                 qPrintable(cache.lastError()));

        const Message first =
            Message::fromJson(testMessageJson(QStringLiteral("chat-a"), 1));
        Chat chatA;
        chatA.id = QStringLiteral("chat-a");
        chatA.type = QStringLiteral("direct");
        chatA.title = QStringLiteral("Чат A");
        chatA.hasLastMessage = true;
        chatA.lastMessage = first;
        chatA.lastMessageAtMs = first.createdAtMs;

        const Message latest =
            Message::fromJson(testMessageJson(QStringLiteral("chat-b"), 20));
        Chat chatB;
        chatB.id = QStringLiteral("chat-b");
        chatB.type = QStringLiteral("direct");
        chatB.title = QStringLiteral("Чат B");
        chatB.hasLastMessage = true;
        chatB.lastMessage = latest;
        chatB.lastMessageAtMs = latest.createdAtMs;

        QVERIFY2(cache.saveChats(QVector<Chat>{chatA, chatB}),
                 qPrintable(cache.lastError()));

        QVector<Message> messages;
        for (int index = 1; index <= 15; ++index) {
            messages.append(
                Message::fromJson(testMessageJson(QStringLiteral("chat-a"),
                                                  index)));
        }
        QVERIFY2(cache.saveMessages(messages), qPrintable(cache.lastError()));

        ApiClient api;
        WsClient ws;
        ChatPage page(&api, &cache, &ws);
        page.start(testUserJson());
        flushDeferredDeletes();
        QCOMPARE(page.currentChatId(), QStringLiteral("chat-b"));

        SyncResult result;
        EventEnvelope event;
        event.seq = 100;
        event.type = QStringLiteral("history.pruned");
        event.data = testHistoryPrunedJson(QStringLiteral("chat-a"), 5);
        result.events.append(event);
        result.nextSeq = 100;
        result.serverEpoch = QStringLiteral("test-epoch");
        api.syncReceived(result);
        flushDeferredDeletes();

        // Чат A не открыт, но его кэш и preview обновлены.
        QCOMPARE(page.currentChatId(), QStringLiteral("chat-b"));
        const QVector<Message> remaining =
            cache.loadMessages(QStringLiteral("chat-a"));
        QCOMPARE(remaining.size(), 10);
        QCOMPARE(remaining.first().seq, qint64(6));
        QCOMPARE(remaining.last().seq, qint64(15));

        bool foundChatA = false;
        for (const Chat &chat : cache.loadChats()) {
            if (chat.id != QStringLiteral("chat-a")) {
                continue;
            }
            foundChatA = true;
            QVERIFY(chat.hasLastMessage);
            QCOMPARE(chat.lastMessage.id, QStringLiteral("msg-15"));
            QCOMPARE(chat.lastMessage.seq, qint64(15));
        }
        QVERIFY(foundChatA);

        page.stop();
    }
};

QTEST_MAIN(UiTest)

#include "tst_ui.moc"
