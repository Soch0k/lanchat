#include "chatpage.h"

#include "apiclient.h"
#include "format.h"
#include "rdpcontroller.h"
#include "taskdialog.h"
#include "taskutils.h"

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QJsonValue>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeDatabase>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QShowEvent>
#include <QSplitter>
#include <QStandardPaths>
#include <QStringList>
#include <QTextDocument>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <algorithm>

namespace {

const int kChatIdRole = Qt::UserRole;
const int kMaxAttachments = 10;
const qint64 kMaxFileSize = qint64(2) * 1024 * 1024 * 1024;
const qint64 kLargeFileBytes = qint64(100) * 1024 * 1024;
const int kAttachmentRowHeight = 60;

QString elidedLabel(const QLabel *label, const QString &text, int width)
{
    return QFontMetrics(label->font()).elidedText(text, Qt::ElideRight, width);
}

QString chatMemberCountText(const QJsonObject &chat)
{
    const int count = chat.value(QStringLiteral("members")).toArray().size();
    if (count <= 0)
        return QString();
    return QStringLiteral("Участников: %1").arg(count);
}

bool isRiskySavedAttachment(const QJsonObject &attachment)
{
    const qint64 size = Format::int64Value(attachment, QStringLiteral("size"));
    if (size > kLargeFileBytes)
        return true;
    const QString created = attachment.value(QStringLiteral("created_at")).toString();
    const QDateTime createdDate = QDateTime::fromString(created, Qt::ISODate);
    return createdDate.isValid() && createdDate.daysTo(QDateTime::currentDateTime()) > 30;
}

void clearLayout(QLayout *layout)
{
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *widget = item->widget()) {
            widget->hide();
            delete widget;
        }
        delete item;
    }
}

} // namespace

ChatPage::ChatPage(ApiClient *api, QWidget *parent)
    : QWidget(parent)
    , m_api(api)
    , m_selfId()
    , m_currentChatId()
    , m_loadingMore(false)
    , m_hasMoreMessages(false)
    , m_sending(false)
    , m_lastWsSeq(0)
    , m_chatList(nullptr)
    , m_chatTitle(nullptr)
    , m_chatDetails(nullptr)
    , m_pinButton(nullptr)
    , m_membersButton(nullptr)
    , m_loadOlderButton(nullptr)
    , m_feedScroll(nullptr)
    , m_feed(nullptr)
    , m_feedLayout(nullptr)
    , m_composer(nullptr)
    , m_attachButton(nullptr)
    , m_sendButton(nullptr)
    , m_attachmentBar(nullptr)
    , m_attachmentLayout(nullptr)
    , m_uploadHint(nullptr)
{
    setObjectName(QStringLiteral("chatPage"));
    setupUi();

    connect(m_api, &ApiClient::chatsReceived, this,
            [this](const QJsonArray &chats, bool, const QString &) {
        handleChatsReceived(chats);
    });
    connect(m_api, &ApiClient::chatsFailed, this, &ChatPage::handleChatsFailed);
    connect(m_api, &ApiClient::messagesReceived, this,
            [this](const QString &chatId, const QString &beforeId,
                   const QJsonArray &messages, bool hasMore, const QString &) {
        handleMessagesReceived(chatId, beforeId, messages, hasMore);
    });
    connect(m_api, &ApiClient::messagesFailed, this, &ChatPage::handleMessagesFailed);
    connect(m_api, &ApiClient::messageSent, this, &ChatPage::handleMessageSent);
    connect(m_api, &ApiClient::sendMessageFailed, this,
            [this](const QString &chatId, const QString &clientMsgId,
                   const QString &message, bool) {
        handleSendFailed(chatId, clientMsgId, message);
    });
    connect(m_api, &ApiClient::chatRead, this,
            [this](const QString &chatId, qint64 lastReadSeq) {
        for (int i = 0; i < m_chats.size(); ++i) {
            if (m_chats[i].value(QStringLiteral("id")).toString() != chatId)
                continue;
            QJsonObject chat = m_chats[i];
            chat.insert(QStringLiteral("last_read_seq"), static_cast<double>(lastReadSeq));
            chat.insert(QStringLiteral("unread_count"), 0);
            m_chats[i] = chat;
            rebuildChatList();
            break;
        }
    });
    connect(m_api, &ApiClient::chatPinned, this, [this](const QString &, qint64, int) {
        refreshChats();
        statusMessage(QStringLiteral("Чат закреплён."), 3000);
    });
    connect(m_api, &ApiClient::chatUnpinned, this, [this](const QString &) {
        refreshChats();
        statusMessage(QStringLiteral("Чат откреплён."), 3000);
    });
    connect(m_api, &ApiClient::directChatReady, this,
            [this](const QString &userId, const QJsonObject &chat) {
        const QString chatId = chat.value(QStringLiteral("id")).toString();
        refreshChats();
        if (m_pendingChatUsers.remove(userId)) {
            if (!chatId.isEmpty())
                openChat(chatId);
            return;
        }
        const QString name = m_pendingTaskUsers.take(userId);
        if (name.isNull() && !m_pendingTaskUsers.contains(userId))
            return;
        if (!chatId.isEmpty())
            openTaskDialog(chatId, QString(), userId);
    });
    connect(m_api, &ApiClient::requestFailed, this,
            [this](const QString &operation, const QString &message,
                   const QString &, int) {
        if (operation == QStringLiteral("createDirectChat")) {
            m_pendingTaskUsers.clear();
            m_pendingChatUsers.clear();
            statusMessage(message, 8000);
            QMessageBox::warning(this, QStringLiteral("Личный чат"), message);
        } else if (operation == QStringLiteral("pinChat")
                   || operation == QStringLiteral("unpinChat")
                   || operation == QStringLiteral("markRead")) {
            statusMessage(message, 6000);
        }
    });

    connect(m_api, &ApiClient::messageSaved, this,
            [this](const QString &, const QJsonArray &, const QString &notice) {
        statusMessage(notice.isEmpty()
                      ? QStringLiteral("Сохранено в «Избранное». Файлы не защищены от автоочистки.")
                      : notice, 8000);
    });
    connect(m_api, &ApiClient::fileSaved, this,
            [this](const QString &, const QJsonObject &, const QString &notice) {
        statusMessage(notice.isEmpty()
                      ? QStringLiteral("Файл сохранён в «Избранное». Он не защищён от автоочистки.")
                      : notice, 8000);
    });
    connect(m_api, &ApiClient::savedFailed, this,
            [this](const QString &message) {
        statusMessage(message, 8000);
        QMessageBox::warning(this, QStringLiteral("Избранное"), message);
    });

    connect(m_api, &ApiClient::uploadStarted, this,
            [this](const QString &localId, const QJsonObject &session) {
        const int index = pendingIndex(localId);
        if (index < 0) {
            const QString orphanUploadId =
                    session.value(QStringLiteral("id")).toString().isEmpty()
                    ? session.value(QStringLiteral("upload_id")).toString()
                    : session.value(QStringLiteral("id")).toString();
            if (!orphanUploadId.isEmpty())
                m_api->cancelUpload(localId, orphanUploadId);
            return;
        }
        PendingAttachment &pending = m_pendingAttachments[index];
        pending.uploadId = session.value(QStringLiteral("id")).toString();
        if (pending.uploadId.isEmpty())
            pending.uploadId = session.value(QStringLiteral("upload_id")).toString();
        const qint64 suggested =
                static_cast<qint64>(session.value(QStringLiteral("chunk_size")).toDouble());
        if (suggested >= 64 * 1024)
            pending.chunkSize = qBound<qint64>(qint64(64) * 1024, suggested, qint64(16) * 1024 * 1024);
        pending.received = static_cast<qint64>(
                    session.value(QStringLiteral("received_bytes")).toDouble());
        if (pending.received < 0)
            pending.received = 0;
        pending.statusLabel->setText(QStringLiteral("Загрузка…"));
        startNextUploadChunk(index);
    });
    connect(m_api, &ApiClient::uploadProgress, this,
            [this](const QString &localId, const QString &, qint64 received,
                   qint64 total) {
        const int index = pendingIndex(localId);
        if (index < 0)
            return;
        PendingAttachment &pending = m_pendingAttachments[index];
        pending.chunkInFlight = false;
        pending.received = qMax<qint64>(pending.received, received);
        if (total > 0)
            pending.size = total;
        updateAttachmentRow(index);
        if (pending.received >= pending.size) {
            if (!pending.completing) {
                pending.completing = true;
                pending.statusLabel->setText(QStringLiteral("Завершение…"));
                m_api->completeUpload(pending.localId, pending.uploadId, pending.sha256);
            }
        } else {
            startNextUploadChunk(index);
        }
    });
    connect(m_api, &ApiClient::uploadCompleted, this,
            [this](const QString &localId, const QString &, const QJsonObject &attachment) {
        const int index = pendingIndex(localId);
        if (index < 0)
            return;
        PendingAttachment &pending = m_pendingAttachments[index];
        pending.attachmentId = attachment.value(QStringLiteral("id")).toString();
        pending.completed = true;
        pending.completing = false;
        pending.chunkInFlight = false;
        pending.received = pending.size;
        updateAttachmentRow(index);
        updateSendState();
    });
    connect(m_api, &ApiClient::uploadFailed, this,
            [this](const QString &localId, const QString &uploadId,
                   const QString &message, const QString &, bool) {
        const int index = pendingIndex(localId);
        if (index >= 0) {
            if (!uploadId.isEmpty())
                m_api->cancelUpload(localId, uploadId);
            removePendingAttachment(index, false);
        }
        statusMessage(message, 8000);
    });
    connect(m_api, &ApiClient::uploadCanceled, this,
            [this](const QString &localId, const QString &) {
        const int index = pendingIndex(localId);
        if (index >= 0)
            removePendingAttachment(index, false);
    });

    connect(m_api, &ApiClient::downloadProgress, this,
            [this](const QString &, const QString &, qint64 received, qint64 total) {
        if (!isVisible())
            return;
        if (total > 0) {
            statusMessage(QStringLiteral("Скачивание файла: %1%")
                          .arg(int(received * 100 / total)), 2000);
        }
    });
    connect(m_api, &ApiClient::downloadFinished, this,
            [this](const QString &, const QString &, const QString &path) {
        if (!isVisible())
            return;
        statusMessage(QStringLiteral("Файл сохранён: %1").arg(path), 8000);
    });
    connect(m_api, &ApiClient::downloadFailed, this,
            [this](const QString &, const QString &, const QString &message,
                   const QString &) {
        if (!isVisible())
            return;
        statusMessage(message, 8000);
        QMessageBox::warning(this, QStringLiteral("Скачивание"), message);
    });

    connect(m_api, &ApiClient::taskCreated, this,
            [this](const QString &, const QJsonObject &task,
                   const QJsonObject &card, qint64) {
        handleTaskCreated(QString(), task, card);
    });
    connect(m_api, &ApiClient::taskActionFailed, this,
            [this](const QString &operation, const QString &message) {
        if (operation == QLatin1String("getTask"))
            m_taskFetchPending.clear();
        statusMessage(message, 8000);
    });
    connect(m_api, &ApiClient::taskFetched, this,
            [this](const QJsonObject &task) {
        const QString taskId = task.value(QStringLiteral("id")).toString();
        if (taskId.isEmpty())
            return;
        m_taskFetchPending.remove(taskId);
        m_taskCache.insert(taskId, task);
        bool changed = false;
        QJsonObject changedMessage;
        for (int i = 0; i < m_messages.size(); ++i) {
            QJsonObject message = m_messages[i];
            const QString messageTaskId =
                    message.value(QStringLiteral("task_id")).toString();
            if (messageTaskId != taskId
                    && message.value(QStringLiteral("task")).toObject()
                       .value(QStringLiteral("id")).toString() != taskId) {
                continue;
            }
            message.insert(QStringLiteral("task"), task);
            m_messages[i] = message;
            changedMessage = message;
            changed = true;
        }
        if (changed) {
            rebuildFeed(false, true);
            const QJsonObject chat = currentChat();
            const QJsonObject last =
                    chat.value(QStringLiteral("last_message")).toObject();
            if (last.value(QStringLiteral("id")).toString()
                    == changedMessage.value(QStringLiteral("id")).toString()) {
                updateChatPreview(m_currentChatId, changedMessage, false);
            }
        }
    });
    connect(m_api, &ApiClient::supportInfoReceived, this,
            &ChatPage::showRdpDialog);
    connect(m_api, &ApiClient::supportInfoFailed, this,
            [this](const QString &, const QString &message) {
        statusMessage(message, 8000);
        QMessageBox::warning(this, QStringLiteral("RDP"), message);
    });
    connect(m_api, &ApiClient::rdpAuditRecorded, this,
            [this](const QString &, const QJsonObject &) {
        statusMessage(QStringLiteral("Запуск RDP записан в аудит."), 5000);
    });
    connect(m_api, &ApiClient::rdpAuditFailed, this,
            [this](const QString &, const QString &message) {
        statusMessage(QStringLiteral("Не удалось записать RDP-аудит: %1").arg(message), 8000);
    });

    connect(m_api, &ApiClient::syncReceived, this,
            [this](const QJsonArray &events, qint64 nextSeq, bool hasMore,
                   const QString &serverEpoch) {
        handleSyncReceived(events, nextSeq, hasMore, serverEpoch);
    });
    connect(m_api, &ApiClient::syncFailed, this, [this](const QString &message) {
        statusMessage(QStringLiteral("Синхронизация: %1").arg(message), 8000);
        refreshChats();
        if (!m_currentChatId.isEmpty())
            loadMessages(false);
    });

    connect(qApp, &QApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive && isVisible())
            markCurrentChatRead();
    });

    updateChatHeader();
    updateSendState();
}

void ChatPage::setupUi()
{
    setStyleSheet(QStringLiteral(
        "QWidget#chatPage { background-color: #ffffff; }"
        "QFrame#chatHeader { background-color: #1f3b57; }"
        "QLabel#chatHeaderTitle { color: #ffffff; font-size: 15pt; font-weight: 600; }"
        "QLabel#chatHeaderDetails { color: #b7cee2; font-size: 9pt; }"
        "QPushButton#headerButton {"
        "  color: #ffffff; background-color: #2f557c; border: 1px solid #547ba2;"
        "  border-radius: 3px; padding: 3px 9px;"
        "}"
        "QPushButton#headerButton:hover { background-color: #3b6793; }"
        "QFrame#chatSidebar { background-color: #f4f7fa; border-right: 1px solid #d9e1e9; }"
        "QLabel#sidebarTitle { color: #40576c; font-weight: 600; padding: 12px 14px 6px 14px; }"
        "QListWidget#chatList { background: transparent; border: none; }"
        "QListWidget#chatList::item { border-bottom: 1px solid #e1e7ee; }"
        "QListWidget#chatList::item:selected { background-color: #d7e7f5; }"
        "QFrame#chatPanel { background-color: #ffffff; }"
        "QScrollArea#messageFeed { border: none; background: #ffffff; }"
        "QWidget#feedWidget { background: #ffffff; }"
        "QFrame#messageBubble { border: 1px solid #dfe6ed; border-radius: 6px; }"
        "QLabel#messageSender { color: #33475a; font-weight: 600; }"
        "QLabel#messageTime { color: #7b8b9a; font-size: 8pt; }"
        "QLabel#messageText { color: #22313f; }"
        "QFrame#attachmentRow { background: #ffffff; border: 1px solid #d9e1e9; border-radius: 4px; }"
        "QPushButton { border: 1px solid #b9c6d3; border-radius: 4px; padding: 3px 9px;"
        "  background: #ffffff; color: #22313f; }"
        "QPushButton:hover { background: #eef4fa; }"
        "QPushButton:disabled { color: #9aa8b5; background: #f2f4f6; }"
        "QPushButton#sendButton { background: #2f6fad; color: #ffffff; border: none;"
        "  padding: 7px 18px; font-weight: 600; }"
        "QPushButton#sendButton:hover { background: #3b7cb9; }"
        "QPushButton#sendButton:disabled { background: #9fb3c6; }"
        "QPlainTextEdit#composer { border: 1px solid #b9c6d3; border-radius: 4px;"
        "  background: #ffffff; color: #22313f; padding: 4px; }"
        "QFrame#attachmentBar { background: #f7f9fb; border-top: 1px solid #dfe6ed; }"
        "QLabel#uploadHint { color: #7b8b9a; font-size: 8.5pt; }"
        "QSplitter::handle { background-color: #d9e1e9; }"));

    QVBoxLayout *pageLayout = new QVBoxLayout(this);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(0);

    QSplitter *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(createSidebar());
    splitter->addWidget(createChatPanel());
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes(QList<int>() << 310 << 760);
    pageLayout->addWidget(splitter, 1);
}

QWidget *ChatPage::createSidebar()
{
    QFrame *sidebar = new QFrame(this);
    sidebar->setObjectName(QStringLiteral("chatSidebar"));
    QVBoxLayout *layout = new QVBoxLayout(sidebar);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    QLabel *title = new QLabel(QStringLiteral("Чаты"), sidebar);
    title->setObjectName(QStringLiteral("sidebarTitle"));
    layout->addWidget(title);

    m_chatList = new QListWidget(sidebar);
    m_chatList->setObjectName(QStringLiteral("chatList"));
    m_chatList->setFrameShape(QFrame::NoFrame);
    m_chatList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_chatList->setUniformItemSizes(true);
    m_chatList->setTextElideMode(Qt::ElideRight);
    m_chatList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_chatList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_chatList->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(m_chatList, 1);

    connect(m_chatList, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem *current, QListWidgetItem *) {
        if (!current)
            return;
        const QString chatId = current->data(kChatIdRole).toString();
        if (!chatId.isEmpty())
            selectChat(chatId);
    });
    connect(m_chatList, &QListWidget::customContextMenuRequested, this,
            [this](const QPoint &position) {
        QListWidgetItem *item = m_chatList->itemAt(position);
        if (item)
            m_chatList->setCurrentItem(item);
        showChatMenu(m_chatList->viewport()->mapToGlobal(position));
    });

    QFrame *bottom = new QFrame(sidebar);
    QVBoxLayout *bottomLayout = new QVBoxLayout(bottom);
    bottomLayout->setContentsMargins(10, 8, 10, 10);
    bottomLayout->setSpacing(6);
    QPushButton *refresh = new QPushButton(QStringLiteral("Обновить чаты"), bottom);
    QPushButton *people = new QPushButton(QStringLiteral("Сотрудники"), bottom);
    QPushButton *tasks = new QPushButton(QStringLiteral("Задания"), bottom);
    QPushButton *saved = new QPushButton(QStringLiteral("Избранное"), bottom);
    bottomLayout->addWidget(refresh);
    bottomLayout->addWidget(people);
    bottomLayout->addWidget(tasks);
    bottomLayout->addWidget(saved);
    layout->addWidget(bottom);
    connect(refresh, &QPushButton::clicked, this, &ChatPage::refreshChats);
    connect(people, &QPushButton::clicked,
            this, &ChatPage::showUserDirectory);
    connect(tasks, &QPushButton::clicked, this, &ChatPage::tasksPageRequested);
    connect(saved, &QPushButton::clicked, this, &ChatPage::savedPageRequested);

    return sidebar;
}

QWidget *ChatPage::createChatPanel()
{
    QFrame *panel = new QFrame(this);
    panel->setObjectName(QStringLiteral("chatPanel"));
    QVBoxLayout *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    QFrame *header = new QFrame(panel);
    header->setObjectName(QStringLiteral("chatHeader"));
    QHBoxLayout *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(14, 9, 14, 9);
    headerLayout->setSpacing(8);
    QVBoxLayout *titles = new QVBoxLayout;
    titles->setSpacing(1);
    m_chatTitle = new QLabel(QStringLiteral("Чаты"), header);
    m_chatTitle->setObjectName(QStringLiteral("chatHeaderTitle"));
    m_chatTitle->setTextFormat(Qt::PlainText);
    m_chatDetails = new QLabel(
                QStringLiteral("Выберите чат в списке слева."), header);
    m_chatDetails->setObjectName(QStringLiteral("chatHeaderDetails"));
    m_chatDetails->setTextFormat(Qt::PlainText);
    m_chatDetails->setWordWrap(true);
    titles->addWidget(m_chatTitle);
    titles->addWidget(m_chatDetails);
    headerLayout->addLayout(titles, 1);

    m_pinButton = new QPushButton(QStringLiteral("Закрепить"), header);
    m_pinButton->setObjectName(QStringLiteral("headerButton"));
    m_membersButton = new QPushButton(QStringLiteral("Участники"), header);
    m_membersButton->setObjectName(QStringLiteral("headerButton"));
    headerLayout->addWidget(m_pinButton);
    headerLayout->addWidget(m_membersButton);
    layout->addWidget(header);

    m_loadOlderButton = new QPushButton(
                QStringLiteral("Загрузить более ранние сообщения"), panel);
    m_loadOlderButton->setFlat(true);
    m_loadOlderButton->hide();
    layout->addWidget(m_loadOlderButton, 0, Qt::AlignHCenter);
    connect(m_loadOlderButton, &QPushButton::clicked, this, [this]() {
        loadMessages(true);
    });

    m_feedScroll = new QScrollArea(panel);
    m_feedScroll->setObjectName(QStringLiteral("messageFeed"));
    m_feedScroll->setWidgetResizable(true);
    m_feedScroll->setFrameShape(QFrame::NoFrame);
    m_feedScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_feed = new QWidget;
    m_feed->setObjectName(QStringLiteral("feedWidget"));
    m_feedLayout = new QVBoxLayout(m_feed);
    m_feedLayout->setContentsMargins(16, 12, 16, 12);
    m_feedLayout->setSpacing(8);
    m_feedLayout->setAlignment(Qt::AlignTop);
    m_feedScroll->setWidget(m_feed);
    layout->addWidget(m_feedScroll, 1);

    m_attachmentBar = new QFrame(panel);
    m_attachmentBar->setObjectName(QStringLiteral("attachmentBar"));
    m_attachmentLayout = new QVBoxLayout(m_attachmentBar);
    m_attachmentLayout->setContentsMargins(12, 6, 12, 6);
    m_attachmentLayout->setSpacing(4);
    m_attachmentBar->hide();
    layout->addWidget(m_attachmentBar);

    QWidget *composerBox = new QWidget(panel);
    QVBoxLayout *composerLayout = new QVBoxLayout(composerBox);
    composerLayout->setContentsMargins(12, 8, 12, 10);
    composerLayout->setSpacing(5);
    QHBoxLayout *composerRow = new QHBoxLayout;
    composerRow->setSpacing(8);
    m_composer = new QPlainTextEdit(composerBox);
    m_composer->setObjectName(QStringLiteral("composer"));
    m_composer->setPlaceholderText(
                QStringLiteral("Сообщение… Enter — отправить, Shift+Enter — новая строка"));
    m_composer->setMaximumHeight(90);
    m_composer->installEventFilter(this);
    m_attachButton = new QPushButton(QStringLiteral("Файл…"), composerBox);
    m_sendButton = new QPushButton(QStringLiteral("Отправить"), composerBox);
    m_sendButton->setObjectName(QStringLiteral("sendButton"));
    composerRow->addWidget(m_composer, 1);
    QVBoxLayout *buttons = new QVBoxLayout;
    buttons->setSpacing(4);
    buttons->addWidget(m_attachButton);
    buttons->addWidget(m_sendButton);
    composerRow->addLayout(buttons);
    composerLayout->addLayout(composerRow);
    m_uploadHint = new QLabel(composerBox);
    m_uploadHint->setObjectName(QStringLiteral("uploadHint"));
    m_uploadHint->setWordWrap(true);
    composerLayout->addWidget(m_uploadHint);
    layout->addWidget(composerBox);

    connect(m_pinButton, &QPushButton::clicked, this, [this]() {
        const QJsonObject chat = currentChat();
        if (chat.isEmpty())
            return;
        const QString chatId = chat.value(QStringLiteral("id")).toString();
        if (chat.value(QStringLiteral("pinned")).toBool())
            m_api->unpinChat(chatId);
        else
            m_api->pinChat(chatId);
    });
    connect(m_membersButton, &QPushButton::clicked,
            this, &ChatPage::showMembers);
    connect(m_attachButton, &QPushButton::clicked, this, &ChatPage::attachFiles);
    connect(m_sendButton, &QPushButton::clicked,
            this, &ChatPage::sendCurrentMessage);
    connect(m_composer, &QPlainTextEdit::textChanged,
            this, &ChatPage::updateSendState);

    return panel;
}

void ChatPage::start()
{
    m_lastWsSeq = 0;
    m_serverEpoch.clear();
    m_loadingMore = false;
    m_hasMoreMessages = false;
    m_notifiedTaskIds.clear();
    m_taskCache.clear();
    m_taskFetchPending.clear();
    refreshChats();
}

void ChatPage::stop()
{
    clearLayout(m_feedLayout);
    m_messages.clear();
    m_chats.clear();
    m_users.clear();
    m_self = QJsonObject();
    m_selfId.clear();
    m_currentChatId.clear();
    m_oldestMessageId.clear();
    m_hasMoreMessages = false;
    m_loadingMore = false;
    m_sending = false;
    m_lastWsSeq = 0;
    m_serverEpoch.clear();
    m_pendingTaskUsers.clear();
    m_pendingChatUsers.clear();
    m_pendingOpenChatId.clear();
    m_notifiedTaskIds.clear();
    m_taskCache.clear();
    m_taskFetchPending.clear();
    m_chatList->clear();
    for (int i = m_pendingAttachments.size() - 1; i >= 0; --i) {
        if (m_pendingAttachments[i].row)
            delete m_pendingAttachments[i].row;
    }
    m_pendingAttachments.clear();
    m_attachmentBar->hide();
    m_loadOlderButton->hide();
    m_composer->clear();
    updateChatHeader();
    updateSendState();
    emit unreadCountChanged(0);
}

void ChatPage::setCurrentUser(const QJsonObject &user)
{
    m_self = user;
    m_selfId = user.value(QStringLiteral("id")).toString();
    if (!m_selfId.isEmpty())
        m_users.insert(m_selfId, m_self);
    updateChatHeader();
}

void ChatPage::setUsers(const QJsonArray &users)
{
    for (const QJsonValue &value : users) {
        const QJsonObject user = value.toObject();
        const QString id = user.value(QStringLiteral("id")).toString();
        if (!id.isEmpty())
            m_users.insert(id, user);
    }
    rebuildChatList();
    if (!m_currentChatId.isEmpty()) {
        rebuildFeed(false, true);
        updateChatHeader();
    }
}

void ChatPage::refreshChats()
{
    m_api->fetchChats(100);
}

void ChatPage::reloadCurrentChat()
{
    if (!m_currentChatId.isEmpty() && !m_loadingMore) {
        // Manual refresh should re-read task cards from the server instead of
        // trusting the session cache.
        m_taskCache.clear();
        m_taskFetchPending.clear();
        loadMessages(false);
    }
}

void ChatPage::openChat(const QString &chatId)
{
    if (chatId.isEmpty())
        return;
    if (chatById(chatId).isEmpty()) {
        m_pendingOpenChatId = chatId;
        refreshChats();
        return;
    }
    selectChat(chatId);
}

QString ChatPage::currentChatId() const
{
    return m_currentChatId;
}

QString ChatPage::chatTitle(const QString &chatId) const
{
    const QJsonObject chat = chatById(chatId);
    if (chat.isEmpty())
        return QStringLiteral("Чат");
    return Format::chatTitle(chat, m_selfId, m_users);
}

int ChatPage::unreadTotal() const
{
    int total = 0;
    for (const QJsonObject &chat : m_chats)
        total += chatUnread(chat);
    return total;
}

QJsonObject ChatPage::chatById(const QString &chatId) const
{
    for (const QJsonObject &chat : m_chats) {
        if (chat.value(QStringLiteral("id")).toString() == chatId)
            return chat;
    }
    return QJsonObject();
}

QJsonObject ChatPage::currentChat() const
{
    return chatById(m_currentChatId);
}

int ChatPage::chatUnread(const QJsonObject &chat) const
{
    if (chat.contains(QStringLiteral("unread_count")))
        return qMax(0, chat.value(QStringLiteral("unread_count")).toInt());
    return qMax(0, chat.value(QStringLiteral("unread")).toInt());
}

bool ChatPage::isChatActive(const QString &chatId) const
{
    return chatId == m_currentChatId && isVisible()
            && window() && window()->isActiveWindow();
}

void ChatPage::sortChats()
{
    std::sort(m_chats.begin(), m_chats.end(),
              [](const QJsonObject &left, const QJsonObject &right) {
        const bool leftPinned = left.value(QStringLiteral("pinned")).toBool();
        const bool rightPinned = right.value(QStringLiteral("pinned")).toBool();
        if (leftPinned != rightPinned)
            return leftPinned;
        if (leftPinned) {
            const QString leftAt = left.value(QStringLiteral("pinned_at")).toString();
            const QString rightAt = right.value(QStringLiteral("pinned_at")).toString();
            if (leftAt != rightAt)
                return leftAt > rightAt;
        }
        const QString leftLast = left.value(QStringLiteral("last_message_at")).toString();
        const QString rightLast = right.value(QStringLiteral("last_message_at")).toString();
        if (leftLast != rightLast)
            return leftLast > rightLast;
        return left.value(QStringLiteral("id")).toString()
                < right.value(QStringLiteral("id")).toString();
    });
}

void ChatPage::rebuildChatList()
{
    const QString selectedId = m_currentChatId;
    const int listScroll = m_chatList->verticalScrollBar()->value();
    QString firstChatId;
    {
        const QSignalBlocker blocker(m_chatList);
        m_chatList->clear();

        for (const QJsonObject &chat : m_chats) {
            const QString chatId = chat.value(QStringLiteral("id")).toString();
            if (chatId.isEmpty())
                continue;
            if (firstChatId.isEmpty())
                firstChatId = chatId;
            QListWidgetItem *item = new QListWidgetItem(m_chatList);
            item->setData(kChatIdRole, chatId);
            item->setSizeHint(QSize(qMax(240, m_chatList->viewport()->width()), 58));
            rebuildChatItem(item, chat);
            if (chatId == selectedId)
                m_chatList->setCurrentItem(item);
        }

        if (m_chatList->currentItem() == nullptr && !m_chats.isEmpty())
            m_chatList->setCurrentRow(0);
    }

    QTimer::singleShot(0, this, [this, listScroll]() {
        m_chatList->verticalScrollBar()->setValue(listScroll);
    });

    if (!m_pendingOpenChatId.isEmpty() && !chatById(m_pendingOpenChatId).isEmpty()) {
        const QString toOpen = m_pendingOpenChatId;
        m_pendingOpenChatId.clear();
        QTimer::singleShot(0, this, [this, toOpen]() { selectChat(toOpen); });
    } else if (m_currentChatId.isEmpty() && !firstChatId.isEmpty()) {
        QTimer::singleShot(0, this, [this, firstChatId]() {
            if (m_currentChatId.isEmpty())
                selectChat(firstChatId);
        });
    }

    updateUnread();
}

void ChatPage::rebuildChatItem(QListWidgetItem *item, const QJsonObject &chat)
{
    const QString title = Format::chatTitle(chat, m_selfId, m_users);
    const QString preview = Format::chatPreview(chat);
    const int unread = chatUnread(chat);
    const bool pinned = chat.value(QStringLiteral("pinned")).toBool();

    QWidget *row = new QWidget;
    row->setAttribute(Qt::WA_TransparentForMouseEvents);
    QHBoxLayout *layout = new QHBoxLayout(row);
    layout->setContentsMargins(10, 5, 10, 5);
    layout->setSpacing(6);

    QVBoxLayout *texts = new QVBoxLayout;
    texts->setSpacing(1);
    QLabel *titleLabel = new QLabel(row);
    titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    titleLabel->setTextFormat(Qt::PlainText);
    QFont titleFont = titleLabel->font();
    titleFont.setBold(unread > 0);
    titleLabel->setFont(titleFont);
    titleLabel->setText(elidedLabel(titleLabel,
                                    (pinned ? QStringLiteral("★ ") : QString()) + title,
                                    220));
    QLabel *previewLabel = new QLabel(row);
    previewLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    previewLabel->setTextFormat(Qt::PlainText);
    previewLabel->setStyleSheet(QStringLiteral("color: #667786; font-size: 9pt;"));
    previewLabel->setText(elidedLabel(previewLabel, preview, 224));
    texts->addWidget(titleLabel);
    texts->addWidget(previewLabel);
    layout->addLayout(texts, 1);

    if (unread > 0) {
        QLabel *badge = new QLabel(unread > 99 ? QStringLiteral("99+")
                                               : QString::number(unread), row);
        badge->setAttribute(Qt::WA_TransparentForMouseEvents);
        badge->setAlignment(Qt::AlignCenter);
        badge->setFixedSize(24, 22);
        badge->setStyleSheet(QStringLiteral(
            "background-color: #c43737; color: white; border-radius: 11px;"
            "font-size: 8.5pt; font-weight: 600;"));
        layout->addWidget(badge, 0, Qt::AlignVCenter);
    }

    QString tooltip = title;
    if (!preview.isEmpty())
        tooltip += QStringLiteral("\n") + preview;
    if (unread > 0)
        tooltip += QStringLiteral("\nНепрочитанных: %1").arg(unread);
    if (pinned)
        tooltip += QStringLiteral("\nЗакреплён");
    row->setToolTip(Qt::convertFromPlainText(tooltip));
    row->setStyleSheet(QStringLiteral("background: transparent;"));
    m_chatList->setItemWidget(item, row);
}

void ChatPage::updateChatHeader()
{
    const QJsonObject chat = currentChat();
    if (chat.isEmpty()) {
        m_chatTitle->setText(QStringLiteral("Чаты"));
        m_chatDetails->setText(QStringLiteral("Выберите чат в списке слева."));
        m_pinButton->hide();
        m_membersButton->hide();
        m_uploadHint->clear();
        return;
    }

    m_chatTitle->setText(Format::chatTitle(chat, m_selfId, m_users));
    QString details = Format::chatTypeLabel(chat.value(QStringLiteral("type")).toString());
    const QString memberCount = chatMemberCountText(chat);
    if (!memberCount.isEmpty())
        details += QStringLiteral(" · ") + memberCount;
    if (chat.value(QStringLiteral("type")).toString() == QLatin1String("saved"))
        details += QStringLiteral(" · сервис для пересылки, не архив");
    m_chatDetails->setText(details);
    m_pinButton->show();
    m_membersButton->show();
    if (chat.value(QStringLiteral("type")).toString() == QLatin1String("saved"))
        m_membersButton->hide();
    updatePinButton();
    if (chat.value(QStringLiteral("type")).toString() == QLatin1String("saved")) {
        m_uploadHint->setText(
                    QStringLiteral("«Избранное» — пересылка, не хранение. "
                                   "Файлы могут быть удалены автоочисткой."));
    }
}

void ChatPage::updatePinButton()
{
    const QJsonObject chat = currentChat();
    if (chat.isEmpty()) {
        m_pinButton->hide();
        return;
    }
    const bool pinned = chat.value(QStringLiteral("pinned")).toBool();
    m_pinButton->setText(pinned ? QStringLiteral("Открепить")
                                : QStringLiteral("Закрепить"));
}

void ChatPage::updateUnread()
{
    emit unreadCountChanged(unreadTotal());
}

void ChatPage::mergeUsersFromChat(const QJsonObject &chat)
{
    const QJsonArray members = chat.value(QStringLiteral("members")).toArray();
    for (const QJsonValue &value : members) {
        const QJsonObject member = value.toObject();
        const QJsonObject user = member.value(QStringLiteral("user")).toObject();
        const QString id = user.value(QStringLiteral("id")).toString();
        if (!id.isEmpty())
            m_users.insert(id, user);
    }
    const QJsonObject lastMessage = chat.value(QStringLiteral("last_message")).toObject();
    Q_UNUSED(lastMessage);
}

QString ChatPage::userDisplayName(const QString &userId) const
{
    if (userId == m_selfId && !m_self.isEmpty()) {
        const QString name = Format::userDisplayName(m_self);
        if (name != QStringLiteral("Сотрудник"))
            return name;
    }
    const auto it = m_users.constFind(userId);
    if (it != m_users.constEnd())
        return Format::userDisplayName(it.value());
    return QStringLiteral("Сотрудник");
}

void ChatPage::selectChat(const QString &chatId)
{
    if (chatId == m_currentChatId && !m_messages.isEmpty()) {
        markCurrentChatRead();
        return;
    }
    m_currentChatId = chatId;
    m_messages.clear();
    m_oldestMessageId.clear();
    m_hasMoreMessages = false;
    m_loadingMore = false;
    updateChatHeader();
    clearFeed();
    QLabel *loading = new QLabel(QStringLiteral("Загрузка сообщений…"), m_feed);
    loading->setStyleSheet(QStringLiteral("color: #7b8b9a;"));
    m_feedLayout->addWidget(loading);
    m_feedLayout->addStretch(1);
    m_loadOlderButton->hide();
    loadMessages(false);
    updateSendState();
    if (m_composer && m_composer->isEnabled())
        m_composer->setFocus();
}

void ChatPage::loadMessages(bool older)
{
    if (m_currentChatId.isEmpty() || m_loadingMore)
        return;
    if (older && (!m_hasMoreMessages || m_oldestMessageId.isEmpty()))
        return;
    m_loadingMore = true;
    if (older) {
        m_loadOlderButton->setEnabled(false);
        m_loadOlderButton->setText(QStringLiteral("Загрузка…"));
    }
    m_api->fetchMessages(m_currentChatId,
                         older ? m_oldestMessageId : QString(), 50);
}

void ChatPage::clearFeed()
{
    clearLayout(m_feedLayout);
}

void ChatPage::rebuildFeed(bool scrollToBottom, bool keepScroll)
{
    QScrollBar *scrollBar = m_feedScroll->verticalScrollBar();
    const int oldValue = scrollBar->value();
    const int oldMaximum = scrollBar->maximum();

    clearLayout(m_feedLayout);

    if (m_messages.isEmpty()) {
        QLabel *empty = new QLabel(
                    m_currentChatId.isEmpty()
                    ? QStringLiteral("Выберите чат в списке слева.")
                    : QStringLiteral("Сообщений пока нет. Напишите первым."),
                    m_feed);
        empty->setAlignment(Qt::AlignCenter);
        empty->setStyleSheet(QStringLiteral("color: #7b8b9a; padding: 20px;"));
        m_feedLayout->addWidget(empty);
    } else {
        for (const QJsonObject &message : m_messages)
            m_feedLayout->addWidget(createMessageWidget(message));
    }
    m_feedLayout->addStretch(1);

    m_loadOlderButton->setText(QStringLiteral("Загрузить более ранние сообщения"));
    m_loadOlderButton->setEnabled(true);
    m_loadOlderButton->setVisible(m_hasMoreMessages && !m_messages.isEmpty());

    if (scrollToBottom) {
        QTimer::singleShot(0, this, [this]() {
            QScrollBar *bar = m_feedScroll->verticalScrollBar();
            bar->setValue(bar->maximum());
        });
    } else if (keepScroll) {
        QTimer::singleShot(0, this, [this, oldValue, oldMaximum]() {
            QScrollBar *bar = m_feedScroll->verticalScrollBar();
            bar->setValue(oldValue + (bar->maximum() - oldMaximum));
        });
    }
}

QWidget *ChatPage::createMessageWidget(const QJsonObject &message)
{
    const QString senderId = message.value(QStringLiteral("sender_id")).toString();
    const bool self = !senderId.isEmpty() && senderId == m_selfId;
    const bool deleted = Format::messageIsDeleted(message);
    const QString type = message.value(QStringLiteral("type")).toString();

    QWidget *wrapper = new QWidget(m_feed);
    QHBoxLayout *row = new QHBoxLayout(wrapper);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);

    if (type == QLatin1String("system")) {
        QLabel *system = new QLabel(message.value(QStringLiteral("text")).toString(),
                                    wrapper);
        system->setAlignment(Qt::AlignCenter);
        system->setStyleSheet(QStringLiteral("color: #7b8b9a; font-style: italic;"));
        system->setWordWrap(true);
        row->addWidget(system, 1);
        return wrapper;
    }

    QFrame *bubble = new QFrame(wrapper);
    bubble->setObjectName(QStringLiteral("messageBubble"));
    bubble->setMaximumWidth(660);
    bubble->setStyleSheet(self
                          ? QStringLiteral("QFrame#messageBubble { background: #dcebf8;"
                                           " border: 1px solid #c3d8eb; border-radius: 6px; }")
                          : QStringLiteral("QFrame#messageBubble { background: #f4f7fa;"
                                           " border: 1px solid #dfe6ed; border-radius: 6px; }"));
    QVBoxLayout *bubbleLayout = new QVBoxLayout(bubble);
    bubbleLayout->setContentsMargins(10, 7, 10, 8);
    bubbleLayout->setSpacing(4);

    QHBoxLayout *meta = new QHBoxLayout;
    meta->setSpacing(6);
    QLabel *sender = new QLabel(
                Format::messageSenderName(message, currentChat(), m_selfId, m_users),
                bubble);
    sender->setObjectName(QStringLiteral("messageSender"));
    sender->setTextFormat(Qt::PlainText);
    QLabel *time = new QLabel(
                Format::messageTime(message.value(QStringLiteral("created_at")).toString()),
                bubble);
    time->setObjectName(QStringLiteral("messageTime"));
    meta->addWidget(sender);
    meta->addWidget(time);
    if (!message.value(QStringLiteral("edited_at")).toString().isEmpty()) {
        QLabel *edited = new QLabel(QStringLiteral("изменено"), bubble);
        edited->setObjectName(QStringLiteral("messageTime"));
        meta->addWidget(edited);
    }
    meta->addStretch(1);
    bubbleLayout->addLayout(meta);

    if (deleted) {
        QLabel *removed = new QLabel(QStringLiteral("Сообщение удалено"), bubble);
        removed->setStyleSheet(QStringLiteral("color: #7b8b9a; font-style: italic;"));
        bubbleLayout->addWidget(removed);
    } else {
        const QJsonObject task = message.value(QStringLiteral("task")).toObject();
        if (type == QLatin1String("task") && !task.isEmpty()) {
            appendTaskCard(bubble, task);
        } else if (type == QLatin1String("task")) {
            // Message history returns only task_id; the full card is fetched
            // asynchronously. Keep a usable placeholder in the meantime.
            QHBoxLayout *placeholder = new QHBoxLayout;
            QLabel *label = new QLabel(QStringLiteral("Задание"), bubble);
            label->setTextFormat(Qt::PlainText);
            label->setStyleSheet(QStringLiteral("color: #40576c; font-weight: 600;"));
            placeholder->addWidget(label, 1);
            const QString taskId =
                    message.value(QStringLiteral("task_id")).toString();
            if (!taskId.isEmpty()) {
                QPushButton *open = new QPushButton(QStringLiteral("Открыть"), bubble);
                connect(open, &QPushButton::clicked, this, [this, taskId]() {
                    emit taskOpenRequested(taskId);
                });
                placeholder->addWidget(open);
            }
            bubbleLayout->addLayout(placeholder);
        }

        const QString text = message.value(QStringLiteral("text")).toString();
        if (!text.isEmpty()) {
            QLabel *textLabel = new QLabel(text, bubble);
            textLabel->setObjectName(QStringLiteral("messageText"));
            textLabel->setTextFormat(Qt::PlainText);
            textLabel->setWordWrap(true);
            textLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
            textLabel->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(textLabel, &QWidget::customContextMenuRequested, this,
                    [this, message, textLabel](const QPoint &position) {
                showMessageMenu(message,
                                textLabel->mapToGlobal(position));
            });
            bubbleLayout->addWidget(textLabel);
        }

        const QJsonArray attachments =
                message.value(QStringLiteral("attachments")).toArray();
        for (const QJsonValue &value : attachments) {
            const QJsonObject attachment = value.toObject();
            QFrame *attachmentRow = new QFrame(bubble);
            attachmentRow->setObjectName(QStringLiteral("attachmentRow"));
            QHBoxLayout *attachmentLayout = new QHBoxLayout(attachmentRow);
            attachmentLayout->setContentsMargins(8, 5, 8, 5);
            attachmentLayout->setSpacing(7);

            const bool attachmentDeleted =
                    !attachment.value(QStringLiteral("deleted_at")).toString().isEmpty();
            QLabel *file = new QLabel(attachmentRow);
            file->setTextFormat(Qt::RichText);
            file->setText(
                QStringLiteral("<b>%1</b><br/><span style=\"color:#667786;font-size:8.5pt;\">%2</span>")
                .arg(Format::attachmentName(attachment).toHtmlEscaped(),
                     attachmentDeleted
                     ? QStringLiteral("удалён автоочисткой")
                     : Format::attachmentMeta(attachment).toHtmlEscaped()));
            file->setWordWrap(true);
            attachmentLayout->addWidget(file, 1);

            QPushButton *download = new QPushButton(
                        attachmentDeleted ? QStringLiteral("Удалён")
                                          : QStringLiteral("Скачать"),
                        attachmentRow);
            download->setEnabled(!attachmentDeleted);
            connect(download, &QPushButton::clicked, this,
                    [this, attachment]() { downloadAttachment(attachment); });
            attachmentLayout->addWidget(download);

            if (!attachmentDeleted) {
                QPushButton *save = new QPushButton(QStringLiteral("★"),
                                                    attachmentRow);
                save->setToolTip(QStringLiteral("Сохранить файл в «Избранное» "
                                                "(не защищён от автоочистки)"));
                connect(save, &QPushButton::clicked, this,
                        [this, attachment]() { saveAttachmentToFavorites(attachment); });
                attachmentLayout->addWidget(save);
            }

            attachmentRow->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(attachmentRow, &QWidget::customContextMenuRequested, this,
                    [this, attachment, attachmentRow](const QPoint &position) {
                QMenu menu(this);
                if (attachment.value(QStringLiteral("deleted_at")).toString().isEmpty()) {
                    QAction *downloadAction = menu.addAction(QStringLiteral("Скачать"));
                    QAction *saveAction = menu.addAction(
                                QStringLiteral("Сохранить в «Избранное»"));
                    QAction *chosen = menu.exec(attachmentRow->mapToGlobal(position));
                    if (chosen == downloadAction)
                        downloadAttachment(attachment);
                    else if (chosen == saveAction)
                        saveAttachmentToFavorites(attachment);
                }
            });
            bubbleLayout->addWidget(attachmentRow);
        }
    }

    wrapper->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(wrapper, &QWidget::customContextMenuRequested, this,
            [this, message, wrapper](const QPoint &position) {
        showMessageMenu(message, wrapper->mapToGlobal(position));
    });
    bubble->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(bubble, &QWidget::customContextMenuRequested, this,
            [this, message, bubble](const QPoint &position) {
        showMessageMenu(message, bubble->mapToGlobal(position));
    });

    if (self) {
        row->addStretch(1);
        row->addWidget(bubble);
    } else {
        row->addWidget(bubble);
        row->addStretch(1);
    }
    return wrapper;
}

void ChatPage::appendTaskCard(QWidget *bubble, const QJsonObject &task)
{
    const QString priority = task.value(QStringLiteral("priority")).toString();
    const QString status = task.value(QStringLiteral("status")).toString();
    const bool cancelled = status == QLatin1String("cancelled");
    const QString color = cancelled ? QStringLiteral("#8A8F98")
                                    : TaskRules::priorityColor(priority);
    const QString tint = cancelled
            ? QStringLiteral("#f1f3f5")
            : priority == QLatin1String("deadline")
              ? QStringLiteral("#fff6d6")
              : priority == QLatin1String("urgent")
                ? QStringLiteral("#fde8e7")
                : QStringLiteral("#f1f3f5");
    const bool overdue = TaskRules::isTaskOverdue(task);

    QFrame *card = new QFrame(bubble);
    card->setObjectName(QStringLiteral("taskCard"));
    card->setStyleSheet(
        QStringLiteral("QFrame#taskCard { background: %1; border: 1px solid %2;"
                       " border-left: 4px solid %2; border-radius: 4px; }")
        .arg(tint, color));
    QVBoxLayout *layout = new QVBoxLayout(card);
    layout->setContentsMargins(9, 7, 9, 7);
    layout->setSpacing(3);

    QHBoxLayout *head = new QHBoxLayout;
    head->setSpacing(6);
    QLabel *title = new QLabel(task.value(QStringLiteral("title")).toString(), card);
    title->setTextFormat(Qt::PlainText);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    title->setFont(titleFont);
    title->setWordWrap(true);
    head->addWidget(title, 1);
    QLabel *chip = new QLabel(cancelled ? QStringLiteral("Отменено")
                                        : TaskRules::priorityLabel(priority), card);
    chip->setAlignment(Qt::AlignCenter);
    chip->setStyleSheet(
        QStringLiteral("background: %1; color: %2; border-radius: 3px;"
                       "padding: 1px 6px; font-size: 8pt; font-weight: 600;")
        .arg(color, cancelled ? QStringLiteral("#FFFFFF")
                              : TaskRules::priorityTextColor(priority)));
    head->addWidget(chip);
    layout->addLayout(head);

    QStringList meta;
    meta.append(QStringLiteral("Исполнитель: %1")
                .arg(userDisplayName(task.value(QStringLiteral("assignee_id")).toString())));
    meta.append(TaskRules::dueSummary(task));
    meta.append(TaskRules::statusLabel(status));
    QLabel *metaLabel = new QLabel(meta.join(QStringLiteral(" · ")), card);
    metaLabel->setTextFormat(Qt::PlainText);
    metaLabel->setStyleSheet(QStringLiteral("color: #40576c; font-size: 8.5pt;"));
    metaLabel->setWordWrap(true);
    layout->addWidget(metaLabel);

    QHBoxLayout *footer = new QHBoxLayout;
    if (overdue) {
        QLabel *overdueLabel = new QLabel(QStringLiteral("Просрочено"), card);
        overdueLabel->setTextFormat(Qt::PlainText);
        overdueLabel->setStyleSheet(
            QStringLiteral("color: #b00020; font-weight: 600; font-size: 8.5pt;"));
        footer->addWidget(overdueLabel);
    }
    footer->addStretch(1);
    QPushButton *open = new QPushButton(QStringLiteral("Открыть"), card);
    const QString taskId = task.value(QStringLiteral("id")).toString();
    connect(open, &QPushButton::clicked, this, [this, taskId]() {
        if (!taskId.isEmpty())
            emit taskOpenRequested(taskId);
    });
    footer->addWidget(open);
    layout->addLayout(footer);

    QVBoxLayout *bubbleLayout = qobject_cast<QVBoxLayout *>(bubble->layout());
    if (bubbleLayout)
        bubbleLayout->addWidget(card);
}

void ChatPage::updateMessageInCurrent(const QJsonObject &message)
{
    const QString id = message.value(QStringLiteral("id")).toString();
    if (id.isEmpty())
        return;
    const QJsonObject task = message.value(QStringLiteral("task")).toObject();
    const QString taskId = task.value(QStringLiteral("id")).toString();
    if (!taskId.isEmpty())
        m_taskCache.insert(taskId, task);
    for (int i = 0; i < m_messages.size(); ++i) {
        if (m_messages[i].value(QStringLiteral("id")).toString() != id)
            continue;
        // WS message.created for a task card does not carry the Task object,
        // while task.created does. Do not lose it when the message frame wins
        // the race.
        QJsonObject merged = message;
        if (!merged.contains(QStringLiteral("task"))
                && m_messages[i].contains(QStringLiteral("task"))) {
            merged.insert(QStringLiteral("task"),
                          m_messages[i].value(QStringLiteral("task")));
        }
        m_messages[i] = merged;
        return;
    }
    m_messages.append(message);
    std::sort(m_messages.begin(), m_messages.end(),
              [](const QJsonObject &left, const QJsonObject &right) {
        return Format::int64Value(left, QStringLiteral("seq"))
                < Format::int64Value(right, QStringLiteral("seq"));
    });
}

void ChatPage::updateChatPreview(const QString &chatId, const QJsonObject &message,
                                 bool incrementUnread)
{
    for (int i = 0; i < m_chats.size(); ++i) {
        if (m_chats[i].value(QStringLiteral("id")).toString() != chatId)
            continue;
        QJsonObject chat = m_chats[i];
        QJsonObject previewMessage = message;
        const QJsonObject oldLast =
                chat.value(QStringLiteral("last_message")).toObject();
        const bool alreadyLast = oldLast.value(QStringLiteral("id")).toString()
                == previewMessage.value(QStringLiteral("id")).toString();
        if (alreadyLast
                && !previewMessage.contains(QStringLiteral("task"))
                && oldLast.contains(QStringLiteral("task"))) {
            previewMessage.insert(QStringLiteral("task"),
                                  oldLast.value(QStringLiteral("task")));
        }
        chat.insert(QStringLiteral("last_message"), previewMessage);
        chat.insert(QStringLiteral("last_message_at"),
                    previewMessage.value(QStringLiteral("created_at")).toString());
        if (incrementUnread && !alreadyLast)
            chat.insert(QStringLiteral("unread_count"), chatUnread(chat) + 1);
        m_chats[i] = chat;
        sortChats();
        rebuildChatList();
        if (chatId == m_currentChatId)
            updateChatHeader();
        return;
    }
    refreshChats();
}

void ChatPage::markCurrentChatRead()
{
    if (!isVisible() || !window() || !window()->isActiveWindow())
        return;
    const QJsonObject chat = currentChat();
    if (chat.isEmpty())
        return;
    qint64 lastSeq = 0;
    if (!m_messages.isEmpty())
        lastSeq = Format::int64Value(m_messages.last(), QStringLiteral("seq"));
    if (lastSeq <= 0)
        return;
    const qint64 readSeq = Format::int64Value(chat, QStringLiteral("last_read_seq"));
    if (lastSeq <= readSeq)
        return;

    for (int i = 0; i < m_chats.size(); ++i) {
        if (m_chats[i].value(QStringLiteral("id")).toString() != m_currentChatId)
            continue;
        QJsonObject updated = m_chats[i];
        updated.insert(QStringLiteral("last_read_seq"), static_cast<double>(lastSeq));
        updated.insert(QStringLiteral("unread_count"), 0);
        m_chats[i] = updated;
        break;
    }
    rebuildChatList();
    m_api->markRead(m_currentChatId, lastSeq);
}

void ChatPage::showChatMenu(const QPoint &globalPosition)
{
    QListWidgetItem *item = m_chatList->currentItem();
    if (!item)
        return;
    const QString chatId = item->data(kChatIdRole).toString();
    const QJsonObject chat = chatById(chatId);
    if (chat.isEmpty())
        return;

    QMenu menu(this);
    QAction *open = menu.addAction(QStringLiteral("Открыть"));
    menu.addSeparator();
    const bool pinned = chat.value(QStringLiteral("pinned")).toBool();
    QAction *pin = menu.addAction(pinned ? QStringLiteral("Открепить")
                                         : QStringLiteral("Закрепить"));
    menu.addSeparator();
    QAction *refresh = menu.addAction(QStringLiteral("Обновить список"));
    QAction *chosen = menu.exec(globalPosition);
    if (chosen == open) {
        selectChat(chatId);
    } else if (chosen == pin) {
        if (pinned)
            m_api->unpinChat(chatId);
        else
            m_api->pinChat(chatId);
    } else if (chosen == refresh) {
        refreshChats();
    }
}

void ChatPage::showMessageMenu(const QJsonObject &message,
                               const QPoint &globalPosition)
{
    QMenu menu(this);
    QAction *copy = nullptr;
    QAction *save = nullptr;
    QAction *createTask = nullptr;
    QAction *openTask = nullptr;

    if (!Format::messageIsDeleted(message)) {
        const bool hasText =
                !message.value(QStringLiteral("text")).toString().trimmed().isEmpty();
        const bool hasAttachments =
                !message.value(QStringLiteral("attachments")).toArray().isEmpty();
        if (hasText)
            copy = menu.addAction(QStringLiteral("Копировать текст"));
        if (hasText || hasAttachments) {
            save = menu.addAction(QStringLiteral("Сохранить в «Избранное»"));
            save->setToolTip(QStringLiteral("Текст и вложения. «Избранное» не "
                                            "защищает файлы от автоочистки."));
        }
    }

    const QJsonObject task = message.value(QStringLiteral("task")).toObject();
    if (!task.isEmpty()) {
        menu.addSeparator();
        openTask = menu.addAction(QStringLiteral("Открыть задание"));
    }

    if (!Format::messageIsDeleted(message) && m_api->canCreateTasks()
            && currentChat().value(QStringLiteral("type")).toString()
               != QLatin1String("saved")) {
        menu.addSeparator();
        createTask = menu.addAction(QStringLiteral("Создать задание"));
    }

    if (menu.isEmpty())
        return;
    QAction *chosen = menu.exec(globalPosition);
    if (!chosen)
        return;
    if (chosen == copy) {
        QApplication::clipboard()->setText(
                    message.value(QStringLiteral("text")).toString());
    } else if (chosen == save) {
        saveMessageToFavorites(message);
    } else if (chosen == createTask) {
        showTaskForMessage(message);
    } else if (chosen == openTask) {
        emit taskOpenRequested(task.value(QStringLiteral("id")).toString());
    }
}

void ChatPage::showMembers()
{
    const QJsonObject chat = currentChat();
    if (chat.isEmpty())
        return;
    const QJsonArray members = chat.value(QStringLiteral("members")).toArray();

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Участники — %1")
                          .arg(Format::chatTitle(chat, m_selfId, m_users)));
    dialog.resize(440, 420);
    QVBoxLayout *layout = new QVBoxLayout(&dialog);
    QLabel *hint = new QLabel(
                QStringLiteral("ПКМ по сотруднику: выдать задание или, для "
                               "администратора, подключиться по RDP."), &dialog);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: #667786;"));
    layout->addWidget(hint);

    QListWidget *list = new QListWidget(&dialog);
    list->setContextMenuPolicy(Qt::CustomContextMenu);
    list->setTextElideMode(Qt::ElideRight);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    for (const QJsonValue &value : members) {
        const QJsonObject member = value.toObject();
        const QString userId = member.value(QStringLiteral("user_id")).toString();
        if (userId.isEmpty())
            continue;
        QString name = Format::memberName(member, m_users);
        if (name == QStringLiteral("Сотрудник"))
            name = userDisplayName(userId);
        const QString role = member.value(QStringLiteral("role")).toString()
                == QLatin1String("owner")
                ? QStringLiteral(" · владелец") : QString();
        QListWidgetItem *item = new QListWidgetItem(name + role, list);
        item->setData(Qt::UserRole, userId);
        item->setToolTip(Qt::convertFromPlainText(item->text()));
    }
    layout->addWidget(list, 1);
    QPushButton *close = new QPushButton(QStringLiteral("Закрыть"), &dialog);
    layout->addWidget(close, 0, Qt::AlignRight);
    connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);

    connect(list, &QListWidget::itemDoubleClicked, &dialog,
            [this, &dialog, list](QListWidgetItem *item) {
        if (!item || !m_api->canCreateTasks())
            return;
        const QString userId = item->data(Qt::UserRole).toString();
        dialog.accept();
        showTaskForUser(userId);
    });
    connect(list, &QListWidget::customContextMenuRequested, &dialog,
            [this, &dialog, list](const QPoint &position) {
        QListWidgetItem *item = list->itemAt(position);
        if (!item)
            return;
        const QString userId = item->data(Qt::UserRole).toString();
        QMenu menu(list);
        QAction *task = nullptr;
        QAction *rdp = nullptr;
        if (m_api->canCreateTasks())
            task = menu.addAction(QStringLiteral("Выдать задание"));
        if (m_api->isAdmin())
            rdp = menu.addAction(QStringLiteral("Подключиться RDP"));
        if (!task && !rdp)
            return;
        QAction *chosen = menu.exec(list->mapToGlobal(position));
        if (!chosen)
            return;
        dialog.accept();
        if (chosen == task)
            showTaskForUser(userId);
        else if (chosen == rdp)
            m_api->getSupportInfo(userId);
    });

    if (members.isEmpty()) {
        QLabel *empty = new QLabel(QStringLiteral("Список участников недоступен."), &dialog);
        layout->addWidget(empty);
    }
    dialog.exec();
}

void ChatPage::showUserDirectory()
{
    if (m_users.size() <= 1)
        m_api->fetchUsers(QString(), 100);

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Сотрудники"));
    dialog.resize(520, 480);
    QVBoxLayout *layout = new QVBoxLayout(&dialog);
    QLabel *hint = new QLabel(
                QStringLiteral("Справочник сотрудников (первая страница). ПКМ: "
                               "написать, выдать задание; для администратора — "
                               "подключиться по RDP."), &dialog);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: #667786;"));
    layout->addWidget(hint);

    QListWidget *list = new QListWidget(&dialog);
    list->setContextMenuPolicy(Qt::CustomContextMenu);
    list->setTextElideMode(Qt::ElideRight);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QList<QJsonObject> people = m_users.values();
    std::sort(people.begin(), people.end(),
              [](const QJsonObject &left, const QJsonObject &right) {
        return Format::userDisplayName(left).localeAwareCompare(
                    Format::userDisplayName(right)) < 0;
    });
    for (const QJsonObject &user : people) {
        const QString id = user.value(QStringLiteral("id")).toString();
        if (id.isEmpty() || id == m_selfId)
            continue;
        QString role = user.value(QStringLiteral("role")).toString();
        if (role == QLatin1String("admin"))
            role = QStringLiteral("администратор");
        else if (role == QLatin1String("manager"))
            role = QStringLiteral("руководитель");
        else if (role == QLatin1String("employee"))
            role = QStringLiteral("сотрудник");
        const QString login = Format::userLogin(user);
        const QString position = user.value(QStringLiteral("position")).toString();
        QStringList details;
        if (!login.isEmpty())
            details.append(login);
        if (!role.isEmpty())
            details.append(role);
        if (!position.isEmpty())
            details.append(position);
        QListWidgetItem *item = new QListWidgetItem(
                    Format::userDisplayName(user)
                    + (details.isEmpty()
                       ? QString()
                       : QStringLiteral(" · ") + details.join(QStringLiteral(" · "))),
                    list);
        item->setData(Qt::UserRole, id);
        item->setToolTip(Qt::convertFromPlainText(item->text()));
    }
    layout->addWidget(list, 1);
    if (list->count() == 0) {
        QLabel *empty = new QLabel(
                    QStringLiteral("Справочник ещё загружается или пуст. "
                                   "Закройте окно и откройте снова."), &dialog);
        empty->setWordWrap(true);
        empty->setStyleSheet(QStringLiteral("color: #7b8b9a;"));
        layout->addWidget(empty);
    }
    QPushButton *close = new QPushButton(QStringLiteral("Закрыть"), &dialog);
    layout->addWidget(close, 0, Qt::AlignRight);
    connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);

    auto openDirect = [this, &dialog](const QString &userId) {
        dialog.accept();
        m_pendingChatUsers.insert(userId);
        statusMessage(QStringLiteral("Открываем личный чат…"), 3000);
        m_api->createDirectChat(userId);
    };

    connect(list, &QListWidget::itemDoubleClicked, &dialog,
            [openDirect](QListWidgetItem *item) {
        if (item)
            openDirect(item->data(Qt::UserRole).toString());
    });
    connect(list, &QListWidget::customContextMenuRequested, &dialog,
            [this, &dialog, list, openDirect](const QPoint &position) {
        QListWidgetItem *item = list->itemAt(position);
        if (!item)
            return;
        const QString userId = item->data(Qt::UserRole).toString();
        QMenu menu(list);
        QAction *write = menu.addAction(QStringLiteral("Написать"));
        QAction *task = nullptr;
        QAction *rdp = nullptr;
        if (m_api->canCreateTasks())
            task = menu.addAction(QStringLiteral("Выдать задание"));
        if (m_api->isAdmin())
            rdp = menu.addAction(QStringLiteral("Подключиться RDP"));
        QAction *chosen = menu.exec(list->mapToGlobal(position));
        if (!chosen)
            return;
        if (chosen == write) {
            openDirect(userId);
        } else if (chosen == task) {
            dialog.accept();
            showTaskForUser(userId);
        } else if (chosen == rdp) {
            dialog.accept();
            m_api->getSupportInfo(userId);
        }
    });

    dialog.exec();
}

void ChatPage::showTaskForMessage(const QJsonObject &message)
{
    if (!m_api->canCreateTasks()) {
        QMessageBox::information(this, QStringLiteral("Задание"),
                                 QStringLiteral("Создавать задания могут только "
                                                "руководители и администраторы."));
        return;
    }
    const QJsonObject chat = currentChat();
    if (chat.isEmpty())
        return;
    const QString type = chat.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("saved")) {
        QMessageBox::information(this, QStringLiteral("Задание"),
                                 QStringLiteral("В «Избранном» нельзя создать задание. "
                                                "Откройте личный или групповой чат."));
        return;
    }

    QString assigneeId;
    if (type == QLatin1String("direct")) {
        assigneeId = Format::chatPeerId(chat, m_selfId);
    } else {
        assigneeId = message.value(QStringLiteral("sender_id")).toString();
    }
    if (assigneeId.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Задание"),
                             QStringLiteral("Не удалось определить исполнителя из "
                                            "контекста сообщения."));
        return;
    }
    if (assigneeId == m_selfId && type == QLatin1String("direct")) {
        assigneeId = Format::chatPeerId(chat, m_selfId);
    }
    openTaskDialog(m_currentChatId,
                   message.value(QStringLiteral("id")).toString(), assigneeId);
}

void ChatPage::showTaskForUser(const QString &userId)
{
    if (!m_api->canCreateTasks()) {
        QMessageBox::information(this, QStringLiteral("Задание"),
                                 QStringLiteral("Создавать задания могут только "
                                                "руководители и администраторы."));
        return;
    }
    if (userId.isEmpty())
        return;

    const QJsonObject chat = currentChat();
    if (userId == m_selfId) {
        if (chat.isEmpty()
                || chat.value(QStringLiteral("type")).toString()
                   != QLatin1String("direct")) {
            QMessageBox::information(
                        this, QStringLiteral("Задание"),
                        QStringLiteral("Задание себе можно выдать из личного чата "
                                       "или из контекстного меню своего сообщения: "
                                       "в группе сервер требует исходное сообщение."));
            return;
        }
        openTaskDialog(m_currentChatId, QString(), userId);
        return;
    }

    if (!chat.isEmpty()
            && chat.value(QStringLiteral("type")).toString() == QLatin1String("direct")
            && Format::chatPeerId(chat, m_selfId) == userId) {
        openTaskDialog(m_currentChatId, QString(), userId);
        return;
    }

    m_pendingTaskUsers.insert(userId, userDisplayName(userId));
    statusMessage(QStringLiteral("Открываем личный чат с сотрудником…"), 4000);
    m_api->createDirectChat(userId);
}

void ChatPage::openTaskDialog(const QString &chatId, const QString &sourceMessageId,
                              const QString &assigneeId)
{
    if (chatId.isEmpty() || assigneeId.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Задание"),
                             QStringLiteral("Не удалось определить чат или исполнителя."));
        return;
    }
    TaskDialog dialog(m_api, chatId, sourceMessageId, assigneeId,
                      userDisplayName(assigneeId), this);
    if (dialog.exec() == QDialog::Accepted && sourceMessageId.isEmpty())
        openChat(chatId);
}

void ChatPage::showRdpDialog(const QString &userId, const QJsonObject &supportInfo)
{
    if (!m_api->isAdmin())
        return;

    const QString host = supportInfo.value(QStringLiteral("rdp_host")).toString().trimmed();
    const int port = supportInfo.value(QStringLiteral("rdp_port")).toInt(3389);
    const bool enabled = supportInfo.value(QStringLiteral("rdp_enabled")).toBool();
    const bool available = supportInfo.value(QStringLiteral("available")).toBool()
            || (enabled && !host.isEmpty());
    const QString name = supportInfo.value(QStringLiteral("full_name")).toString().isEmpty()
            ? userDisplayName(userId)
            : supportInfo.value(QStringLiteral("full_name")).toString();
    QString instructions = supportInfo.value(QStringLiteral("instructions")).toString();
    if (instructions.isEmpty()) {
        instructions = QStringLiteral(
                    "RDP должен быть включён в Windows целевого пользователя "
                    "(NLA, брандмауэр, порт 3389). Приложение только запускает "
                    "системный клиент mstsc и не хранит пароли Windows.");
    }

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("RDP — %1").arg(name));
    dialog.resize(500, 330);
    QVBoxLayout *layout = new QVBoxLayout(&dialog);
    QLabel *heading = new QLabel(name, &dialog);
    heading->setTextFormat(Qt::PlainText);
    heading->setStyleSheet(QStringLiteral("font-size: 16px; font-weight: 600;"));
    layout->addWidget(heading);
    QLabel *info = new QLabel(
                QStringLiteral("Хост: %1\nПорт: %2\nРазрешено пользователем: %3\nДоступно: %4")
                .arg(host.isEmpty() ? QStringLiteral("не задан") : host)
                .arg(port)
                .arg(enabled ? QStringLiteral("да") : QStringLiteral("нет"))
                .arg(available ? QStringLiteral("да") : QStringLiteral("нет")),
                &dialog);
    info->setTextFormat(Qt::PlainText);
    layout->addWidget(info);
    QLabel *hint = new QLabel(instructions, &dialog);
    hint->setTextFormat(Qt::PlainText);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: #506272;"));
    layout->addWidget(hint);
    QLabel *security = new QLabel(
                QStringLiteral("Пароль Windows не запрашивается и не сохраняется. "
                               "RDP-трафик идёт напрямую по LAN, не через сервер "
                               "мессенджера. Запуск фиксируется в аудите."),
                &dialog);
    security->setTextFormat(Qt::PlainText);
    security->setWordWrap(true);
    security->setStyleSheet(QStringLiteral("color: #7b8b9a; font-size: 8.5pt;"));
    layout->addWidget(security);
    layout->addStretch(1);

    QHBoxLayout *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    QPushButton *close = new QPushButton(QStringLiteral("Закрыть"), &dialog);
    QPushButton *connectButton = new QPushButton(QStringLiteral("Подключиться"), &dialog);
    connectButton->setDefault(true);
    connectButton->setEnabled(available);
    buttons->addWidget(close);
    buttons->addWidget(connectButton);
    layout->addLayout(buttons);

    connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(connectButton, &QPushButton::clicked, &dialog,
            [this, &dialog, userId, host, port, name]() {
        QString error;
        const RdpController::Launch launch =
                RdpController::prepareForCurrentPlatform(host, port, &error);
        if (!launch.isValid()) {
            QMessageBox::warning(&dialog, QStringLiteral("RDP"), error);
            return;
        }
        if (!RdpController::launch(launch, &error)) {
            QMessageBox::warning(&dialog, QStringLiteral("RDP"), error);
            return;
        }
        m_api->recordRdpAudit(userId, host, port,
                              RdpController::clientId(launch.client),
                              QStringLiteral("legacy-win7"));
        QMessageBox::information(
                    &dialog, QStringLiteral("RDP"),
                    QStringLiteral("Запущен %1 для %2.\n\nВведите учётные данные "
                                   "Windows в окне RDP. Приложение их не сохраняет.")
                    .arg(RdpController::clientDisplayName(launch.client), name));
        dialog.accept();
    });

    if (!available) {
        QLabel *disabled = new QLabel(
                    enabled
                    ? QStringLiteral("RDP включён, но адрес не задан. "
                                     "Попросите пользователя указать rdp_host.")
                    : QStringLiteral("RDP не разрешён пользователем (rdp_enabled=false)."),
                    &dialog);
        disabled->setTextFormat(Qt::PlainText);
        disabled->setWordWrap(true);
        disabled->setStyleSheet(QStringLiteral("color: #b00020;"));
        layout->addWidget(disabled);
    }
    dialog.exec();
}

void ChatPage::saveMessageToFavorites(const QJsonObject &message)
{
    const QJsonArray attachments =
            message.value(QStringLiteral("attachments")).toArray();
    QStringList attachmentIds;
    bool risky = false;
    for (const QJsonValue &value : attachments) {
        const QJsonObject attachment = value.toObject();
        if (!attachment.value(QStringLiteral("deleted_at")).toString().isEmpty())
            continue;
        const QString id = attachment.value(QStringLiteral("id")).toString();
        if (!id.isEmpty()) {
            attachmentIds.append(id);
            risky = risky || isRiskySavedAttachment(attachment);
        }
    }

    if (risky) {
        const QMessageBox::StandardButton answer = QMessageBox::question(
                    this, QStringLiteral("Избранное"),
                    QStringLiteral("Файл большой или старый. «Избранное» — сервис "
                                   "для пересылки, не для хранения: файлы могут быть "
                                   "удалены автоочисткой. Сохранить?"),
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
    }

    m_api->saveMessage(message.value(QStringLiteral("id")).toString(), attachmentIds);
    statusMessage(QStringLiteral("Сохранение в «Избранное»…"), 3000);
}

void ChatPage::saveAttachmentToFavorites(const QJsonObject &attachment)
{
    if (isRiskySavedAttachment(attachment)) {
        const QMessageBox::StandardButton answer = QMessageBox::question(
                    this, QStringLiteral("Избранное"),
                    QStringLiteral("Файл большой или старый. «Избранное» не защищает "
                                   "от автоочистки: файл может быть удалён. Сохранить?"),
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
    }
    m_api->saveFile(attachment.value(QStringLiteral("id")).toString());
    statusMessage(QStringLiteral("Сохранение файла в «Избранное»…"), 3000);
}

void ChatPage::downloadAttachment(const QJsonObject &attachment)
{
    if (!attachment.value(QStringLiteral("deleted_at")).toString().isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Файл"),
                                 QStringLiteral("Файл удалён автоочисткой и больше "
                                                "недоступен."));
        return;
    }
    QString name = QFileInfo(Format::attachmentName(attachment)).fileName();
    if (name.isEmpty())
        name = QStringLiteral("file");
    QString directory = QStandardPaths::writableLocation(
                QStandardPaths::DocumentsLocation);
    if (directory.isEmpty())
        directory = QDir::homePath();
    const QString path = QFileDialog::getSaveFileName(
                this, QStringLiteral("Сохранить файл"),
                QDir(directory).filePath(name));
    if (path.isEmpty())
        return;
    m_api->downloadFile(attachment.value(QStringLiteral("id")).toString(), path);
    statusMessage(QStringLiteral("Скачивание файла…"), 3000);
}

void ChatPage::sendCurrentMessage()
{
    if (m_sending)
        return;
    const QJsonObject chat = currentChat();
    if (chat.isEmpty()) {
        statusMessage(QStringLiteral("Выберите чат."), 3000);
        return;
    }

    const QString text = m_composer->toPlainText();
    if (text.size() > 10000) {
        QMessageBox::warning(this, QStringLiteral("Сообщение"),
                             QStringLiteral("Текст сообщения не должен превышать "
                                            "10 000 символов."));
        return;
    }
    const bool hasText = !text.trimmed().isEmpty();
    QStringList attachmentIds;
    bool busy = false;
    for (const PendingAttachment &pending : m_pendingAttachments) {
        if (!pending.completed) {
            busy = true;
            continue;
        }
        if (!pending.attachmentId.isEmpty())
            attachmentIds.append(pending.attachmentId);
    }
    if (busy) {
        statusMessage(QStringLiteral("Дождитесь завершения загрузки файлов."), 4000);
        return;
    }
    if (!hasText && attachmentIds.isEmpty())
        return;

    const QString clientMsgId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_sending = true;
    updateSendState();
    statusMessage(QStringLiteral("Отправка…"), 3000);
    m_api->sendMessage(m_currentChatId, text, clientMsgId, QString(), attachmentIds);
}

void ChatPage::attachFiles()
{
    if (m_currentChatId.isEmpty())
        return;
    const int remaining = kMaxAttachments - m_pendingAttachments.size();
    if (remaining <= 0) {
        statusMessage(QStringLiteral("К сообщению можно прикрепить не более %1 файлов.")
                      .arg(kMaxAttachments), 5000);
        return;
    }
    const QString directory = QStandardPaths::writableLocation(
                QStandardPaths::DocumentsLocation);
    const QStringList paths = QFileDialog::getOpenFileNames(
                this, QStringLiteral("Прикрепить файлы"),
                directory.isEmpty() ? QDir::homePath() : directory);
    int added = 0;
    for (const QString &path : paths) {
        if (added >= remaining) {
            statusMessage(QStringLiteral("Лимит — %1 вложений на сообщение.")
                          .arg(kMaxAttachments), 5000);
            break;
        }
        addPendingFile(path);
        ++added;
    }
}

void ChatPage::addPendingFile(const QString &path)
{
    const QFileInfo info(path);
    if (!info.isFile() || info.size() <= 0) {
        statusMessage(QStringLiteral("Файл не найден или пуст: %1").arg(path), 6000);
        return;
    }
    if (info.size() > kMaxFileSize) {
        statusMessage(QStringLiteral("Файл больше 2 ГБ: %1").arg(info.fileName()), 6000);
        return;
    }

    PendingAttachment pending;
    pending.localId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    pending.path = path;
    pending.filename = info.fileName();
    pending.size = info.size();
    const QMimeType mime = QMimeDatabase().mimeTypeForFile(
                path, QMimeDatabase::MatchExtension);
    pending.mime = mime.isValid() ? mime.name() : QStringLiteral("application/octet-stream");

    QWidget *row = new QWidget(m_attachmentBar);
    QHBoxLayout *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    QLabel *name = new QLabel(elidedLabel(m_uploadHint, pending.filename, 180), row);
    name->setToolTip(pending.filename);
    QProgressBar *progress = new QProgressBar(row);
    progress->setRange(0, 100);
    progress->setValue(0);
    progress->setTextVisible(false);
    progress->setFixedWidth(120);
    QLabel *status = new QLabel(QStringLiteral("Подготовка…"), row);
    status->setStyleSheet(QStringLiteral("color: #667786; font-size: 8.5pt;"));
    status->setMinimumWidth(90);
    QPushButton *cancel = new QPushButton(QStringLiteral("Убрать"), row);
    layout->addWidget(name, 1);
    layout->addWidget(progress);
    layout->addWidget(status);
    layout->addWidget(cancel);
    m_attachmentLayout->addWidget(row);
    m_attachmentBar->show();

    pending.row = row;
    pending.statusLabel = status;
    pending.progressBar = progress;
    pending.cancelButton = cancel;
    m_pendingAttachments.append(pending);
    const QString localId = pending.localId;
    updateSendState();

    connect(cancel, &QPushButton::clicked, this, [this, localId]() {
        const int index = pendingIndex(localId);
        if (index >= 0)
            removePendingAttachment(index, true);
    });

    QFutureWatcher<QByteArray> *watcher = new QFutureWatcher<QByteArray>(this);
    connect(watcher, &QFutureWatcher<QByteArray>::finished, this,
            [this, watcher, localId, path]() {
        const QByteArray digest = watcher->result();
        watcher->deleteLater();
        const int index = pendingIndex(localId);
        if (index < 0)
            return;
        if (digest.size() != 32) {
            statusMessage(QStringLiteral("Не удалось прочитать файл: %1").arg(path), 6000);
            removePendingAttachment(index, false);
            return;
        }
        PendingAttachment &pending = m_pendingAttachments[index];
        pending.sha256 = QString::fromLatin1(digest.toHex());
        pending.statusLabel->setText(QStringLiteral("Начало загрузки…"));
        m_api->startUpload(pending.filename, pending.size, pending.sha256,
                           pending.mime, pending.localId);
    });
    watcher->setFuture(QtConcurrent::run([path]() -> QByteArray {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return QByteArray();
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!hash.addData(&file))
            return QByteArray();
        return hash.result();
    }));
}

void ChatPage::updateAttachmentRow(int index)
{
    if (index < 0 || index >= m_pendingAttachments.size())
        return;
    PendingAttachment &pending = m_pendingAttachments[index];
    if (pending.progressBar) {
        const int value = pending.size > 0
                ? int(qBound<qint64>(qint64(0), pending.received * 100 / pending.size, qint64(100)))
                : 0;
        pending.progressBar->setValue(pending.completed ? 100 : value);
    }
    if (pending.statusLabel) {
        if (pending.completed) {
            pending.statusLabel->setText(QStringLiteral("Готово"));
        } else {
            const int value = pending.size > 0
                    ? int(qBound<qint64>(qint64(0), pending.received * 100 / pending.size, qint64(100)))
                    : 0;
            pending.statusLabel->setText(
                        QStringLiteral("%1% · %2 из %3")
                        .arg(value)
                        .arg(Format::bytesLabel(pending.received),
                             Format::bytesLabel(pending.size)));
        }
    }
    if (pending.cancelButton)
        pending.cancelButton->setVisible(!pending.completed);
    updateSendState();
}

void ChatPage::updateSendState()
{
    bool busyUploads = false;
    bool completedAttachment = false;
    for (const PendingAttachment &pending : m_pendingAttachments) {
        if (pending.completed)
            completedAttachment = true;
        else
            busyUploads = true;
    }
    const bool hasText = m_composer
            && !m_composer->toPlainText().trimmed().isEmpty();
    const bool canSend = !m_sending && !m_currentChatId.isEmpty()
            && !busyUploads && (hasText || completedAttachment);
    if (m_sendButton)
        m_sendButton->setEnabled(canSend);
    if (m_attachButton) {
        m_attachButton->setEnabled(!m_sending && !m_currentChatId.isEmpty()
                                   && m_pendingAttachments.size() < kMaxAttachments);
    }
    if (m_composer)
        m_composer->setEnabled(!m_sending && !m_currentChatId.isEmpty());
    if (m_uploadHint) {
        if (busyUploads)
            m_uploadHint->setText(QStringLiteral("Загрузка вложений…"));
        else if (currentChat().value(QStringLiteral("type")).toString()
                 == QLatin1String("saved")) {
            m_uploadHint->setText(
                        QStringLiteral("«Избранное» — пересылка, не хранение. "
                                       "Файлы могут быть удалены автоочисткой."));
        } else {
            m_uploadHint->clear();
        }
    }
}

void ChatPage::clearCompletedAttachments()
{
    for (int index = m_pendingAttachments.size() - 1; index >= 0; --index) {
        if (!m_pendingAttachments[index].completed)
            continue;
        if (m_pendingAttachments[index].row)
            delete m_pendingAttachments[index].row;
        m_pendingAttachments.removeAt(index);
    }
    if (m_pendingAttachments.isEmpty())
        m_attachmentBar->hide();
    updateSendState();
}

void ChatPage::startNextUploadChunk(int index)
{
    if (index < 0 || index >= m_pendingAttachments.size())
        return;
    PendingAttachment &pending = m_pendingAttachments[index];
    if (pending.completed || pending.completing || pending.chunkInFlight)
        return;
    if (pending.uploadId.isEmpty()) {
        pending.statusLabel->setText(QStringLiteral("Нет сессии загрузки"));
        return;
    }
    if (pending.received >= pending.size) {
        pending.completing = true;
        pending.statusLabel->setText(QStringLiteral("Завершение…"));
        m_api->completeUpload(pending.localId, pending.uploadId, pending.sha256);
        return;
    }

    QFile file(pending.path);
    if (!file.open(QIODevice::ReadOnly) || !file.seek(pending.received)) {
        statusMessage(QStringLiteral("Не удалось прочитать файл: %1")
                      .arg(pending.filename), 6000);
        removePendingAttachment(index, true);
        return;
    }
    const qint64 remaining = pending.size - pending.received;
    const qint64 requestSize = qMin(pending.chunkSize, remaining);
    const QByteArray data = file.read(requestSize);
    if (data.isEmpty()) {
        statusMessage(QStringLiteral("Файл изменился во время загрузки: %1")
                      .arg(pending.filename), 6000);
        removePendingAttachment(index, true);
        return;
    }

    pending.chunkInFlight = true;
    pending.statusLabel->setText(QStringLiteral("Загрузка…"));
    m_api->uploadChunk(pending.localId, pending.uploadId, pending.received,
                       data, pending.size);
}

void ChatPage::removePendingAttachment(int index, bool cancelRemote)
{
    if (index < 0 || index >= m_pendingAttachments.size())
        return;
    const PendingAttachment pending = m_pendingAttachments.at(index);
    if (cancelRemote && !pending.uploadId.isEmpty())
        m_api->cancelUpload(pending.localId, pending.uploadId);
    if (pending.row)
        delete pending.row;
    m_pendingAttachments.removeAt(index);
    if (m_pendingAttachments.isEmpty())
        m_attachmentBar->hide();
    updateSendState();
}

int ChatPage::pendingIndex(const QString &localId) const
{
    for (int i = 0; i < m_pendingAttachments.size(); ++i) {
        if (m_pendingAttachments[i].localId == localId)
            return i;
    }
    return -1;
}

void ChatPage::handleChatsReceived(const QJsonArray &chats)
{
    QList<QJsonObject> received;
    for (const QJsonValue &value : chats) {
        const QJsonObject chat = value.toObject();
        if (chat.value(QStringLiteral("id")).toString().isEmpty())
            continue;
        mergeUsersFromChat(chat);
        received.append(chat);
    }
    m_chats = received;
    sortChats();
    if (!m_currentChatId.isEmpty() && chatById(m_currentChatId).isEmpty()) {
        m_currentChatId.clear();
        m_messages.clear();
        m_oldestMessageId.clear();
        m_hasMoreMessages = false;
        clearFeed();
        updateChatHeader();
        updateSendState();
    }
    rebuildChatList();
    if (!m_currentChatId.isEmpty())
        updateChatHeader();
    statusMessage(QStringLiteral("Чатов: %1").arg(m_chats.size()), 3000);
}

void ChatPage::handleChatsFailed(const QString &message)
{
    statusMessage(QStringLiteral("Не удалось загрузить чаты: %1").arg(message), 8000);
}

void ChatPage::handleMessagesReceived(const QString &chatId,
                                      const QString &beforeId,
                                      const QJsonArray &messages, bool hasMore)
{
    m_loadingMore = false;
    if (chatId != m_currentChatId)
        return;

    QList<QJsonObject> incoming;
    for (const QJsonValue &value : messages) {
        const QJsonObject message = value.toObject();
        if (!message.value(QStringLiteral("id")).toString().isEmpty())
            incoming.append(message);
    }

    if (beforeId.isEmpty()) {
        m_messages = incoming;
    } else {
        QSet<QString> existing;
        for (const QJsonObject &message : m_messages)
            existing.insert(message.value(QStringLiteral("id")).toString());
        for (const QJsonObject &message : incoming) {
            if (!existing.contains(message.value(QStringLiteral("id")).toString()))
                m_messages.append(message);
        }
    }
    std::sort(m_messages.begin(), m_messages.end(),
              [](const QJsonObject &left, const QJsonObject &right) {
        return Format::int64Value(left, QStringLiteral("seq"))
                < Format::int64Value(right, QStringLiteral("seq"));
    });
    m_hasMoreMessages = hasMore;
    m_oldestMessageId = m_messages.isEmpty()
            ? QString()
            : m_messages.first().value(QStringLiteral("id")).toString();

    // Message views contain only task_id. Fetch task details so chat cards stay
    // informative after history reload; keep a session cache to avoid repeats.
    for (int i = 0; i < m_messages.size(); ++i) {
        QJsonObject message = m_messages[i];
        if (message.value(QStringLiteral("type")).toString()
                != QLatin1String("task")) {
            continue;
        }
        QJsonObject task = message.value(QStringLiteral("task")).toObject();
        const QString taskId = task.value(QStringLiteral("id")).toString().isEmpty()
                ? message.value(QStringLiteral("task_id")).toString()
                : task.value(QStringLiteral("id")).toString();
        if (taskId.isEmpty())
            continue;
        const auto cached = m_taskCache.constFind(taskId);
        if (cached != m_taskCache.constEnd()) {
            message.insert(QStringLiteral("task"), cached.value());
            m_messages[i] = message;
        } else if (!task.isEmpty()) {
            m_taskCache.insert(taskId, task);
        } else if (!m_taskFetchPending.contains(taskId)) {
            m_taskFetchPending.insert(taskId);
            m_api->getTask(taskId);
        }
    }

    rebuildFeed(beforeId.isEmpty(), !beforeId.isEmpty());
    if (!m_messages.isEmpty()) {
        const QJsonObject last = m_messages.last();
        if (last.value(QStringLiteral("type")).toString() == QLatin1String("task")
                && !last.value(QStringLiteral("task")).toObject().isEmpty()) {
            updateChatPreview(m_currentChatId, last, false);
        }
    }
    if (beforeId.isEmpty())
        markCurrentChatRead();
}

void ChatPage::handleMessagesFailed(const QString &chatId, const QString &message)
{
    m_loadingMore = false;
    m_loadOlderButton->setEnabled(true);
    m_loadOlderButton->setText(QStringLiteral("Загрузить более ранние сообщения"));
    if (chatId == m_currentChatId)
        statusMessage(QStringLiteral("Не удалось загрузить сообщения: %1").arg(message), 8000);
}

void ChatPage::handleMessageSent(const QString &chatId, const QJsonObject &message,
                                 const QString &clientMsgId)
{
    Q_UNUSED(clientMsgId);
    m_sending = false;
    if (chatId == m_currentChatId) {
        updateMessageInCurrent(message);
        rebuildFeed(true, false);
        updateChatPreview(chatId, message, false);
        markCurrentChatRead();
    } else {
        updateChatPreview(chatId, message, false);
    }
    // The draft belonged to the sent message even if the user switched chats
    // while the request was in flight; the composer was disabled meanwhile.
    m_composer->clear();
    clearCompletedAttachments();
    updateSendState();
    statusMessage(QStringLiteral("Сообщение отправлено."), 3000);
}

void ChatPage::handleSendFailed(const QString &chatId, const QString &clientMsgId,
                                const QString &message)
{
    Q_UNUSED(chatId);
    Q_UNUSED(clientMsgId);
    m_sending = false;
    updateSendState();
    statusMessage(QStringLiteral("Не удалось отправить: %1").arg(message), 8000);
}

void ChatPage::handleTaskCreated(const QString &requestId, const QJsonObject &task,
                                 const QJsonObject &card)
{
    Q_UNUSED(requestId);
    const QString taskId = task.value(QStringLiteral("id")).toString();
    const QString assigneeId = task.value(QStringLiteral("assignee_id")).toString();
    if (!taskId.isEmpty()) {
        m_taskFetchPending.remove(taskId);
        m_taskCache.insert(taskId, task);
    }
    if (assigneeId == m_selfId && !taskId.isEmpty()
            && !m_notifiedTaskIds.contains(taskId)) {
        m_notifiedTaskIds.insert(taskId);
        const bool urgent = task.value(QStringLiteral("priority")).toString()
                == QLatin1String("urgent");
        emit notificationRequested(
                    urgent ? QStringLiteral("Срочное задание")
                           : QStringLiteral("Новое задание"),
                    task.value(QStringLiteral("title")).toString(), urgent);
    }

    if (!card.isEmpty()) {
        QJsonObject message = card;
        if (!task.isEmpty())
            message.insert(QStringLiteral("task"), task);
        const QString chatId = message.value(QStringLiteral("chat_id")).toString();
        if (chatId == m_currentChatId && !chatId.isEmpty()) {
            updateMessageInCurrent(message);
            rebuildFeed(true, false);
        }
        const bool fromOther =
                message.value(QStringLiteral("sender_id")).toString() != m_selfId;
        updateChatPreview(chatId, message, fromOther && !isChatActive(chatId));
        if (chatId == m_currentChatId && isChatActive(chatId))
            markCurrentChatRead();
    }
    emit tasksChanged();
}

void ChatPage::handleSyncReceived(const QJsonArray &events, qint64 nextSeq,
                                  bool hasMore, const QString &serverEpoch)
{
    if (!serverEpoch.isEmpty()) {
        if (!m_serverEpoch.isEmpty() && m_serverEpoch != serverEpoch) {
            m_lastWsSeq = 0;
            refreshChats();
            if (!m_currentChatId.isEmpty())
                loadMessages(false);
        }
        m_serverEpoch = serverEpoch;
    }
    for (const QJsonValue &value : events) {
        const QJsonObject event = value.toObject();
        const QString type = event.value(QStringLiteral("type")).toString();
        if (type.isEmpty())
            continue;
        handleWsEvent(type, event.value(QStringLiteral("data")).toObject(),
                      static_cast<qint64>(event.value(QStringLiteral("seq")).toDouble()));
    }
    if (nextSeq > m_lastWsSeq)
        m_lastWsSeq = nextSeq;
    if (hasMore)
        m_api->sync(nextSeq, m_serverEpoch, 500);
}

void ChatPage::notifyIncoming(const QJsonObject &chat, const QJsonObject &message)
{
    const QString sender = Format::messageSenderName(
                message, chat, m_selfId, m_users);
    QString preview = Format::messagePreview(message);
    if (preview.size() > 180)
        preview = preview.left(177) + QStringLiteral("...");
    emit notificationRequested(
                Format::chatTitle(chat, m_selfId, m_users),
                QStringLiteral("%1: %2").arg(sender, preview), false);
}

void ChatPage::handleWsEvent(const QString &eventType, const QJsonObject &data,
                             qint64 seq)
{
    if (seq > m_lastWsSeq)
        m_lastWsSeq = seq;

    if (eventType == QLatin1String("message.created")
            || eventType == QLatin1String("message.updated")) {
        const QJsonObject message = data.value(QStringLiteral("message")).toObject();
        const QString chatId = message.value(QStringLiteral("chat_id")).toString();
        if (chatId.isEmpty())
            return;
        const bool current = chatId == m_currentChatId;
        const bool self = message.value(QStringLiteral("sender_id")).toString() == m_selfId;
        const bool created = eventType == QLatin1String("message.created");
        const bool activeBefore = isChatActive(chatId);

        if (current) {
            const bool atBottom = m_feedScroll->verticalScrollBar()->value()
                    >= m_feedScroll->verticalScrollBar()->maximum() - 40;
            updateMessageInCurrent(message);
            if (created)
                rebuildFeed(self || atBottom, !(self || atBottom));
            else
                rebuildFeed(false, true);
            if (activeBefore && created && !self)
                markCurrentChatRead();
        }

        bool touchesLastMessage = created;
        if (!created) {
            const QJsonObject chat = chatById(chatId);
            const QJsonObject lastMessage =
                    chat.value(QStringLiteral("last_message")).toObject();
            touchesLastMessage = lastMessage.value(QStringLiteral("id")).toString()
                    == message.value(QStringLiteral("id")).toString();
        }
        if (touchesLastMessage) {
            updateChatPreview(chatId, message,
                              created && !self && !activeBefore);
        }
        if (created && !self && !activeBefore
                && message.value(QStringLiteral("type")).toString()
                   != QLatin1String("task")) {
            // Task cards are announced by task.created to avoid a duplicate
            // balloon for the assignee.
            notifyIncoming(chatById(chatId), message);
        }
        return;
    }

    if (eventType == QLatin1String("message.deleted")) {
        const QString messageId = data.value(QStringLiteral("message_id")).toString();
        const QString chatId = data.value(QStringLiteral("chat_id")).toString();
        QJsonObject deletedMessage;
        if (chatId == m_currentChatId) {
            for (int i = 0; i < m_messages.size(); ++i) {
                if (m_messages[i].value(QStringLiteral("id")).toString() != messageId)
                    continue;
                QJsonObject message = m_messages[i];
                message.insert(QStringLiteral("deleted_at"),
                               data.value(QStringLiteral("deleted_at")).toString());
                message.insert(QStringLiteral("text"), QString());
                message.insert(QStringLiteral("attachments"), QJsonArray());
                m_messages[i] = message;
                deletedMessage = message;
                break;
            }
            rebuildFeed(false, true);
        }
        const QJsonObject chat = chatById(chatId);
        const QJsonObject lastMessage =
                chat.value(QStringLiteral("last_message")).toObject();
        if (!deletedMessage.isEmpty()
                && lastMessage.value(QStringLiteral("id")).toString() == messageId) {
            updateChatPreview(chatId, deletedMessage, false);
        }
        return;
    }

    if (eventType == QLatin1String("file.deleted")
            || eventType == QLatin1String("attachment.deleted")) {
        const QString attachmentId =
                data.value(QStringLiteral("attachment_id")).toString();
        bool found = false;
        for (int i = 0; i < m_messages.size(); ++i) {
            QJsonObject message = m_messages[i];
            QJsonArray attachments = message.value(QStringLiteral("attachments")).toArray();
            bool changed = false;
            for (int j = 0; j < attachments.size(); ++j) {
                QJsonObject attachment = attachments[j].toObject();
                if (attachment.value(QStringLiteral("id")).toString() != attachmentId)
                    continue;
                attachment.insert(QStringLiteral("deleted_at"),
                                  data.value(QStringLiteral("deleted_at")).toString());
                attachment.insert(QStringLiteral("deleted_reason"),
                                  data.value(QStringLiteral("reason")).toString());
                attachments[j] = attachment;
                changed = true;
            }
            if (changed) {
                message.insert(QStringLiteral("attachments"), attachments);
                m_messages[i] = message;
                found = true;
            }
        }
        if (found) {
            rebuildFeed(false, true);
            statusMessage(
                        QStringLiteral("Файл удалён автоочисткой и больше недоступен."),
                        6000);
        }
        return;
    }

    if (eventType == QLatin1String("chat.created")
            || eventType == QLatin1String("chat.updated")
            || eventType == QLatin1String("chat.member_added")
            || eventType == QLatin1String("chat.member_removed")
            || eventType == QLatin1String("chat.pinned")
            || eventType == QLatin1String("chat.unpinned")) {
        refreshChats();
        return;
    }

    if (eventType == QLatin1String("read.updated")) {
        if (data.value(QStringLiteral("user_id")).toString() != m_selfId)
            return;
        const QString chatId = data.value(QStringLiteral("chat_id")).toString();
        for (int i = 0; i < m_chats.size(); ++i) {
            if (m_chats[i].value(QStringLiteral("id")).toString() != chatId)
                continue;
            QJsonObject chat = m_chats[i];
            chat.insert(QStringLiteral("last_read_seq"),
                        data.value(QStringLiteral("last_read_seq")).toDouble());
            chat.insert(QStringLiteral("unread_count"), 0);
            m_chats[i] = chat;
            rebuildChatList();
            break;
        }
        return;
    }

    if (eventType == QLatin1String("task.created")) {
        handleTaskCreated(QString(),
                          data.value(QStringLiteral("task")).toObject(),
                          data.value(QStringLiteral("message")).toObject());
        return;
    }

    if (eventType == QLatin1String("task.updated")) {
        const QJsonObject task = data.value(QStringLiteral("task")).toObject();
        const QString taskId = task.value(QStringLiteral("id")).toString();
        if (!taskId.isEmpty())
            m_taskCache.insert(taskId, task);
        for (int i = 0; i < m_messages.size(); ++i) {
            QJsonObject message = m_messages[i];
            if (message.value(QStringLiteral("task_id")).toString() != taskId
                    && message.value(QStringLiteral("task")).toObject()
                       .value(QStringLiteral("id")).toString() != taskId) {
                continue;
            }
            message.insert(QStringLiteral("task"), task);
            m_messages[i] = message;
            rebuildFeed(false, true);
            break;
        }
        emit tasksChanged();
        return;
    }

    if (eventType == QLatin1String("task.status_changed")
            || eventType == QLatin1String("task.cancelled")) {
        const QString taskId = data.value(QStringLiteral("task_id")).toString();
        const QString status = eventType == QLatin1String("task.cancelled")
                ? QStringLiteral("cancelled")
                : data.value(QStringLiteral("status")).toString();
        if (m_taskCache.contains(taskId)) {
            QJsonObject cachedTask = m_taskCache.value(taskId);
            cachedTask.insert(QStringLiteral("status"), status);
            m_taskCache.insert(taskId, cachedTask);
        }
        for (int i = 0; i < m_messages.size(); ++i) {
            QJsonObject message = m_messages[i];
            QJsonObject task = message.value(QStringLiteral("task")).toObject();
            if (task.value(QStringLiteral("id")).toString() != taskId)
                continue;
            task.insert(QStringLiteral("status"), status);
            message.insert(QStringLiteral("task"), task);
            m_messages[i] = message;
            rebuildFeed(false, true);
            break;
        }
        emit tasksChanged();
        return;
    }
}

void ChatPage::handleWsHello(qint64 serverSeq, const QString &serverEpoch,
                             const QString &serverTime)
{
    Q_UNUSED(serverTime);
    if (!m_serverEpoch.isEmpty() && !serverEpoch.isEmpty()
            && m_serverEpoch != serverEpoch) {
        m_serverEpoch = serverEpoch;
        m_lastWsSeq = serverSeq;
        refreshChats();
        if (!m_currentChatId.isEmpty())
            loadMessages(false);
        return;
    }
    m_serverEpoch = serverEpoch;
    if (m_lastWsSeq <= 0) {
        m_lastWsSeq = serverSeq;
        return;
    }
    if (serverSeq > m_lastWsSeq + 1) {
        m_api->sync(m_lastWsSeq, serverEpoch, 500);
    } else if (serverSeq > m_lastWsSeq) {
        m_lastWsSeq = serverSeq;
    }
}

bool ChatPage::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_composer && event->type() == QEvent::KeyPress) {
        QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
        if ((keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter)
                && !(keyEvent->modifiers() & Qt::ShiftModifier)) {
            sendCurrentMessage();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ChatPage::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    QTimer::singleShot(0, this, [this]() {
        if (!m_chatList)
            return;
        const int width = qMax(240, m_chatList->viewport()->width());
        for (int i = 0; i < m_chatList->count(); ++i) {
            if (QListWidgetItem *item = m_chatList->item(i))
                item->setSizeHint(QSize(width, 58));
        }
    });
}

void ChatPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!m_currentChatId.isEmpty() && window() && window()->isActiveWindow())
        markCurrentChatRead();
}
