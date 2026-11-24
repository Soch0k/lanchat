#include "chatpage.h"

#include "apiclient.h"
#include "cache.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QCursor>
#include <QDate>
#include <QDateTime>
#include <QDialog>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStringList>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QUuid>
#include <algorithm>

namespace {

enum ChatListRole {
    ChatIdRole = Qt::UserRole + 1,
    TitleRole,
    PreviewRole,
    TimeRole,
    UnreadRole,
    PinnedRole,
};

constexpr int kMessagePageSize = 50;
constexpr int kMessageTextLimit = 10000;

class ChatListDelegate : public QStyledItemDelegate
{
public:
    explicit ChatListDelegate(QObject *parent = nullptr)
        : QStyledItemDelegate(parent)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return QSize(250, 62);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        const QPalette palette = option.palette;
        const bool selected = option.state & QStyle::State_Selected;
        const bool hovered = option.state & QStyle::State_MouseOver;
        const QRect card = option.rect.adjusted(4, 3, -4, -3);

        if (selected) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(palette.color(QPalette::Highlight));
            painter->drawRoundedRect(card, 8, 8);
        } else if (hovered) {
            QColor hover = palette.color(QPalette::Highlight);
            hover.setAlpha(28);
            painter->setPen(Qt::NoPen);
            painter->setBrush(hover);
            painter->drawRoundedRect(card, 8, 8);
        }

        QRect content = card.adjusted(10, 7, -10, -7);
        const bool pinned = index.data(PinnedRole).toBool();
        if (pinned) {
            const QRect accent(card.left() + 1, card.top() + 9, 3,
                               card.height() - 18);
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(0x2F, 0x6F, 0xED));
            painter->drawRoundedRect(accent, 1.5, 1.5);
            content.adjust(6, 0, 0, 0);
        }

        const QColor primary = selected
            ? palette.color(QPalette::HighlightedText)
            : palette.color(QPalette::Text);
        QColor secondary = selected
            ? palette.color(QPalette::HighlightedText)
            : palette.color(QPalette::Mid);
        if (selected) {
            secondary.setAlpha(190);
        }

        QFont titleFont = option.font;
        titleFont.setBold(true);
        titleFont.setPointSizeF(option.font.pointSizeF() + 0.5);
        const QFontMetrics titleMetrics(titleFont);

        QFont timeFont = option.font;
        timeFont.setPointSizeF(qMax(7.5, option.font.pointSizeF() - 1.5));
        const QFontMetrics timeMetrics(timeFont);

        const QString timeText = index.data(TimeRole).toString();
        const int timeWidth = timeMetrics.horizontalAdvance(timeText);
        const QRect timeRect(content.right() - timeWidth, content.top(),
                             timeWidth, 18);

        painter->setFont(timeFont);
        painter->setPen(secondary);
        painter->drawText(timeRect, Qt::AlignRight | Qt::AlignVCenter, timeText);

        const int titleWidth = qMax(20, content.width() - timeWidth - 8);
        painter->setFont(titleFont);
        painter->setPen(primary);
        painter->drawText(
            QRect(content.left(), content.top(), titleWidth, 20),
            Qt::AlignLeft | Qt::AlignVCenter,
            titleMetrics.elidedText(index.data(TitleRole).toString(),
                                    Qt::ElideRight, titleWidth));

        const int unread = index.data(UnreadRole).toInt();
        const QString unreadText = unread > 99 ? QStringLiteral("99+")
                                               : QString::number(unread);
        QFont badgeFont = option.font;
        badgeFont.setPointSizeF(qMax(7.5, option.font.pointSizeF() - 1.0));
        badgeFont.setBold(true);
        const QFontMetrics badgeMetrics(badgeFont);
        const int badgeWidth = qMax(18, badgeMetrics.horizontalAdvance(unreadText) + 10);
        const int badgeHeight = 17;
        const QRect badgeRect(content.right() - badgeWidth,
                              content.bottom() - badgeHeight + 1,
                              badgeWidth, badgeHeight);

        const int previewWidth = qMax(
            20, content.width() - (unread > 0 ? badgeWidth + 7 : 0));
        QFont previewFont = option.font;
        previewFont.setPointSizeF(qMax(7.5, option.font.pointSizeF() - 0.5));
        const QFontMetrics previewMetrics(previewFont);
        painter->setFont(previewFont);
        painter->setPen(secondary);
        painter->drawText(
            QRect(content.left(), content.top() + 23, previewWidth, 18),
            Qt::AlignLeft | Qt::AlignVCenter,
            previewMetrics.elidedText(index.data(PreviewRole).toString(),
                                      Qt::ElideRight, previewWidth));

        if (unread > 0) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(selected ? palette.color(QPalette::HighlightedText)
                                       : QColor(0x2F, 0x6F, 0xED));
            painter->drawRoundedRect(badgeRect, badgeHeight / 2.0,
                                     badgeHeight / 2.0);
            painter->setFont(badgeFont);
            painter->setPen(selected ? palette.color(QPalette::Highlight)
                                     : QColor(Qt::white));
            painter->drawText(badgeRect, Qt::AlignCenter, unreadText);
        }

        painter->restore();
    }
};

class NewChatDialog : public QDialog
{
public:
    NewChatDialog(const QVector<UserSummary> &users, const QString &currentUserId,
                  QWidget *parent = nullptr)
        : QDialog(parent)
        , m_users(users)
        , m_currentUserId(currentUserId)
    {
        setWindowTitle(QStringLiteral("Новый чат"));
        setModal(true);
        resize(480, 460);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 18, 18, 18);
        layout->setSpacing(10);

        auto *title = new QLabel(QStringLiteral("Выберите сотрудника"), this);
        title->setStyleSheet(QStringLiteral("font-size: 17px; font-weight: 600;"));
        layout->addWidget(title);

        auto *hint = new QLabel(
            QStringLiteral("Будет создан личный чат. Существующий чат с этим "
                           "сотрудником откроется без дубля."),
            this);
        hint->setWordWrap(true);
        hint->setStyleSheet(QStringLiteral("color: palette(mid);"));
        layout->addWidget(hint);

        m_search = new QLineEdit(this);
        m_search->setPlaceholderText(QStringLiteral("Поиск по имени, логину или должности"));
        m_search->setClearButtonEnabled(true);
        layout->addWidget(m_search);

        m_list = new QListWidget(this);
        m_list->setAlternatingRowColors(true);
        m_list->setSelectionMode(QAbstractItemView::SingleSelection);
        m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        layout->addWidget(m_list, 1);

        auto *buttons = new QHBoxLayout;
        buttons->addStretch(1);
        auto *cancelButton = new QPushButton(QStringLiteral("Отмена"), this);
        m_createButton = new QPushButton(QStringLiteral("Создать чат"), this);
        m_createButton->setDefault(true);
        m_createButton->setEnabled(false);
        buttons->addWidget(cancelButton);
        buttons->addWidget(m_createButton);
        layout->addLayout(buttons);

        connect(m_search, &QLineEdit::textChanged, this, [this]() { rebuild(); });
        connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
            const QListWidgetItem *item = m_list->item(row);
            m_createButton->setEnabled(
                item && (item->flags() & Qt::ItemIsEnabled)
                && (item->flags() & Qt::ItemIsSelectable));
        });
        connect(m_list, &QListWidget::itemDoubleClicked, this,
                [this](QListWidgetItem *item) {
                    if (item && (item->flags() & Qt::ItemIsEnabled)) {
                        accept();
                    }
                });
        connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
        connect(m_createButton, &QPushButton::clicked, this, [this]() {
            if (!selectedUserId().isEmpty()) {
                accept();
            }
        });

        rebuild();
    }

    QString selectedUserId() const
    {
        const QListWidgetItem *item = m_list->currentItem();
        if (!item || !(item->flags() & Qt::ItemIsEnabled)) {
            return QString();
        }
        return item->data(Qt::UserRole).toString();
    }

private:
    void rebuild()
    {
        const QString query = m_search->text().trimmed().toLower();
        m_list->clear();

        QVector<UserSummary> filtered;
        for (const UserSummary &user : m_users) {
            if (user.id == m_currentUserId) {
                continue;
            }
            const QString haystack = (user.fullName + QLatin1Char(' ')
                                      + user.username + QLatin1Char(' ')
                                      + user.position)
                                         .toLower();
            if (!query.isEmpty() && !haystack.contains(query)) {
                continue;
            }
            filtered.append(user);
        }

        std::sort(filtered.begin(), filtered.end(),
                  [](const UserSummary &left, const UserSummary &right) {
                      return left.displayName().localeAwareCompare(
                                 right.displayName())
                          < 0;
                  });

        if (filtered.isEmpty()) {
            auto *empty = new QListWidgetItem(
                QStringLiteral("Сотрудники не найдены"), m_list);
            empty->setFlags(Qt::NoItemFlags);
            m_createButton->setEnabled(false);
            return;
        }

        for (const UserSummary &user : filtered) {
            const bool disabled = user.status == QStringLiteral("disabled");
            QString text = user.displayName();
            if (!user.username.isEmpty()) {
                text += QStringLiteral(" · ") + user.username;
            }
            if (disabled) {
                text += QStringLiteral(" (отключён)");
            }
            auto *item = new QListWidgetItem(text, m_list);
            item->setData(Qt::UserRole, user.id);
            if (!user.position.isEmpty()) {
                item->setToolTip(user.position);
            }
            if (disabled) {
                item->setFlags(item->flags() & ~(Qt::ItemIsEnabled
                                                 | Qt::ItemIsSelectable));
            }
        }

        if (m_list->count() > 0
            && (m_list->item(0)->flags() & Qt::ItemIsEnabled)) {
            m_list->setCurrentRow(0);
        }
    }

    QVector<UserSummary> m_users;
    QString m_currentUserId;
    QLineEdit *m_search = nullptr;
    QListWidget *m_list = nullptr;
    QPushButton *m_createButton = nullptr;
};

} // namespace

ChatPage::ChatPage(ApiClient *api, Cache *cache, WsClient *ws, QWidget *parent)
    : QWidget(parent)
    , m_api(api)
    , m_cache(cache)
    , m_ws(ws)
{
    Q_ASSERT(m_api);
    Q_ASSERT(m_cache);
    Q_ASSERT(m_ws);

    setObjectName(QStringLiteral("chatPage"));
    setupUi();

    m_retryTimer = new QTimer(this);
    m_retryTimer->setInterval(2000);
    connect(m_retryTimer, &QTimer::timeout, this, &ChatPage::processOutbox);

    m_readTimer = new QTimer(this);
    m_readTimer->setSingleShot(true);
    m_readTimer->setInterval(400);
    connect(m_readTimer, &QTimer::timeout, this, &ChatPage::flushMarkRead);

    connect(m_api, &ApiClient::chatsReceived, this, &ChatPage::handleChatsReceived);
    connect(m_api, &ApiClient::chatCreated, this, &ChatPage::handleChatCreated);
    connect(m_api, &ApiClient::messagesReceived, this,
            &ChatPage::handleMessagesReceived);
    connect(m_api, &ApiClient::messageSent, this, &ChatPage::handleMessageSent);
    connect(m_api, &ApiClient::chatRead, this, &ChatPage::handleChatRead);
    connect(m_api, &ApiClient::chatPinned, this, &ChatPage::handleChatPinned);
    connect(m_api, &ApiClient::chatUnpinned, this, &ChatPage::handleChatUnpinned);
    connect(m_api, &ApiClient::usersReceived, this, &ChatPage::handleUsersReceived);
    connect(m_api, &ApiClient::syncReceived, this, &ChatPage::handleSyncReceived);
    connect(m_api, &ApiClient::sendMessageFailed, this,
            &ChatPage::handleSendMessageFailed);
    connect(m_api, &ApiClient::requestFailedDetailed, this,
            &ChatPage::handleRequestFailed);
    connect(m_api, &ApiClient::unauthorized, this, &ChatPage::handleUnauthorized);

    connect(m_ws, &WsClient::stateChanged, this, &ChatPage::handleWsStateChanged);
    connect(m_ws, &WsClient::helloReceived, this, &ChatPage::handleWsHello);
    connect(m_ws, &WsClient::eventReceived, this, &ChatPage::handleWsEvent);
    connect(m_ws, &WsClient::tokenExpired, this, [this]() {
        handleWsAuthFailure(
            QStringLiteral("Сессия истекла. Войдите снова."), false);
    });
    connect(m_ws, &WsClient::sessionRevoked, this, [this]() {
        handleWsAuthFailure(
            QStringLiteral("Сессия отозвана администратором. Войдите снова."),
            true);
    });
    connect(m_ws, &WsClient::protocolUnsupported, this, [this](int) {
        showStatus(
            QStringLiteral("Версия протокола сервера не поддерживается клиентом."),
            10000);
        updateConnectionUi();
    });
}

void ChatPage::setupUi()
{
    auto *rootLayout = new QHBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(createSidebar());

    m_contentStack = new QStackedWidget(splitter);
    m_emptyPage = createEmptyArea();
    m_conversationPage = createConversationArea();
    m_contentStack->addWidget(m_emptyPage);
    m_contentStack->addWidget(m_conversationPage);
    m_contentStack->setCurrentWidget(m_emptyPage);
    splitter->addWidget(m_contentStack);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({290, 750});

    rootLayout->addWidget(splitter);

    setStyleSheet(QStringLiteral(
        "QLabel#chatsHeading { font-size: 18px; font-weight: 600; }"
        "QLabel#chatTitle { font-size: 18px; font-weight: 600; }"
        "QLabel#chatSubtitle { color: palette(mid); font-size: 11px; }"
        "QLabel#connectionLabel { font-size: 11px; }"
        "QFrame#chatHeader { border-bottom: 1px solid palette(mid); }"
        "QFrame#composerFrame { border-top: 1px solid palette(mid); }"
        "QFrame#replyBanner { background: palette(alternate-base);"
        " border: 1px solid palette(mid); border-radius: 6px; }"
        "QListWidget#chatList { border: none; outline: none; }"));
}

QWidget *ChatPage::createSidebar()
{
    auto *sidebar = new QWidget(this);
    sidebar->setMinimumWidth(250);
    sidebar->setMaximumWidth(360);

    auto *layout = new QVBoxLayout(sidebar);
    layout->setContentsMargins(10, 12, 10, 10);
    layout->setSpacing(8);

    auto *header = new QHBoxLayout;
    auto *heading = new QLabel(QStringLiteral("Чаты"), sidebar);
    heading->setObjectName(QStringLiteral("chatsHeading"));
    header->addWidget(heading);
    header->addStretch(1);

    m_newChatButton = new QPushButton(QStringLiteral("Новый чат"), sidebar);
    m_newChatButton->setToolTip(QStringLiteral("Создать личный чат с сотрудником"));
    header->addWidget(m_newChatButton);
    layout->addLayout(header);

    m_chatList = new QListWidget(sidebar);
    m_chatList->setObjectName(QStringLiteral("chatList"));
    m_chatList->setItemDelegate(new ChatListDelegate(m_chatList));
    m_chatList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_chatList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_chatList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_chatList->setMouseTracking(true);
    m_chatList->setSpacing(0);
    m_chatList->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(m_chatList, 1);

    m_emptyChatsLabel = new QLabel(
        QStringLiteral("Пока нет чатов.\n\nНажмите «Новый чат», чтобы начать "
                       "переписку с сотрудником."),
        sidebar);
    m_emptyChatsLabel->setAlignment(Qt::AlignCenter);
    m_emptyChatsLabel->setWordWrap(true);
    m_emptyChatsLabel->setStyleSheet(
        QStringLiteral("color: palette(mid); padding: 16px;"));
    m_emptyChatsLabel->hide();
    layout->addWidget(m_emptyChatsLabel, 1);

    auto *hint = new QLabel(
        QStringLiteral("Закреплённые чаты всегда сверху. Правый клик — "
                       "закрепить или отметить прочитанным."),
        sidebar);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: palette(mid); font-size: 10px;"));
    layout->addWidget(hint);

    connect(m_newChatButton, &QPushButton::clicked, this,
            &ChatPage::createNewChat);
    connect(m_chatList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!m_active || row < 0) {
            return;
        }
        const QListWidgetItem *item = m_chatList->item(row);
        if (!item) {
            return;
        }
        const QString chatId = item->data(ChatIdRole).toString();
        if (!chatId.isEmpty() && chatId != m_currentChatId) {
            selectChat(chatId);
        }
    });
    connect(m_chatList, &QListWidget::customContextMenuRequested, this,
            [this](const QPoint &position) {
                if (!m_active) {
                    return;
                }
                QListWidgetItem *item = m_chatList->itemAt(position);
                if (!item) {
                    return;
                }
                const QString chatId = item->data(ChatIdRole).toString();
                Chat *chat = findChat(chatId);
                if (!chat) {
                    return;
                }

                QMenu menu(this);
                QAction *openAction = menu.addAction(QStringLiteral("Открыть"));
                QAction *readAction =
                    menu.addAction(QStringLiteral("Отметить прочитанным"));
                menu.addSeparator();
                QAction *pinAction = menu.addAction(
                    chat->pinned ? QStringLiteral("Открепить")
                                 : QStringLiteral("Закрепить"));

                QAction *chosen =
                    menu.exec(m_chatList->viewport()->mapToGlobal(position));
                if (chosen == openAction) {
                    selectChat(chatId);
                } else if (chosen == readAction) {
                    const qint64 seq = latestSeq(chatId);
                    if (seq > 0) {
                        markReadLocally(chatId, seq);
                        scheduleMarkRead(chatId, seq);
                    }
                } else if (chosen == pinAction) {
                    if (chat->pinned) {
                        m_api->unpinChat(chatId);
                    } else {
                        m_api->pinChat(chatId);
                    }
                }
            });

    return sidebar;
}

QWidget *ChatPage::createConversationArea()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *headerFrame = new QFrame(page);
    headerFrame->setObjectName(QStringLiteral("chatHeader"));
    auto *headerLayout = new QHBoxLayout(headerFrame);
    headerLayout->setContentsMargins(18, 12, 16, 12);
    headerLayout->setSpacing(10);

    auto *titles = new QVBoxLayout;
    titles->setSpacing(1);
    m_chatTitle = new QLabel(QStringLiteral("Чат не выбран"), headerFrame);
    m_chatTitle->setObjectName(QStringLiteral("chatTitle"));
    m_chatTitle->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_chatSubtitle = new QLabel(headerFrame);
    m_chatSubtitle->setObjectName(QStringLiteral("chatSubtitle"));
    titles->addWidget(m_chatTitle);
    titles->addWidget(m_chatSubtitle);
    headerLayout->addLayout(titles, 1);

    m_connectionLabel = new QLabel(QStringLiteral("Нет соединения"), headerFrame);
    m_connectionLabel->setObjectName(QStringLiteral("connectionLabel"));
    headerLayout->addWidget(m_connectionLabel);

    m_pinButton = new QPushButton(QStringLiteral("Закрепить"), headerFrame);
    m_pinButton->setToolTip(QStringLiteral("Закрепить или открепить чат"));
    m_pinButton->setEnabled(false);
    headerLayout->addWidget(m_pinButton);

    connect(m_pinButton, &QPushButton::clicked, this, [this]() {
        Chat *chat = findChat(m_currentChatId);
        if (!chat) {
            return;
        }
        if (chat->pinned) {
            m_api->unpinChat(chat->id);
        } else {
            m_api->pinChat(chat->id);
        }
    });

    layout->addWidget(headerFrame);

    m_scrollArea = new QScrollArea(page);
    m_scrollArea->setObjectName(QStringLiteral("messagesArea"));
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_messagesWidget = new QWidget(m_scrollArea);
    m_messagesWidget->setObjectName(QStringLiteral("messagesWidget"));
    m_messagesLayout = new QVBoxLayout(m_messagesWidget);
    m_messagesLayout->setContentsMargins(18, 14, 18, 14);
    m_messagesLayout->setSpacing(7);
    m_messagesLayout->addStretch(1);
    m_scrollArea->setWidget(m_messagesWidget);
    layout->addWidget(m_scrollArea, 1);

    auto *composerFrame = new QFrame(page);
    composerFrame->setObjectName(QStringLiteral("composerFrame"));
    auto *composerOuter = new QVBoxLayout(composerFrame);
    composerOuter->setContentsMargins(14, 10, 14, 12);
    composerOuter->setSpacing(6);

    m_replyBanner = new QFrame(composerFrame);
    m_replyBanner->setObjectName(QStringLiteral("replyBanner"));
    auto *replyLayout = new QHBoxLayout(m_replyBanner);
    replyLayout->setContentsMargins(8, 5, 6, 5);
    replyLayout->setSpacing(6);
    m_replyLabel = new QLabel(m_replyBanner);
    m_replyLabel->setWordWrap(true);
    m_replyLabel->setTextFormat(Qt::PlainText);
    replyLayout->addWidget(m_replyLabel, 1);
    auto *cancelReply = new QToolButton(m_replyBanner);
    cancelReply->setText(QStringLiteral("×"));
    cancelReply->setToolTip(QStringLiteral("Отменить ответ"));
    replyLayout->addWidget(cancelReply);
    m_replyBanner->hide();
    composerOuter->addWidget(m_replyBanner);

    auto *composerRow = new QHBoxLayout;
    composerRow->setSpacing(8);
    m_composer = new QTextEdit(composerFrame);
    m_composer->setPlaceholderText(
        QStringLiteral("Напишите сообщение… Enter — отправить, Shift+Enter — новая строка"));
    m_composer->setAcceptRichText(false);
    m_composer->setMinimumHeight(44);
    m_composer->setMaximumHeight(120);
    m_composer->installEventFilter(this);
    composerRow->addWidget(m_composer, 1);

    m_sendButton = new QPushButton(QStringLiteral("Отправить"), composerFrame);
    m_sendButton->setMinimumWidth(100);
    m_sendButton->setEnabled(false);
    composerRow->addWidget(m_sendButton, 0, Qt::AlignBottom);
    composerOuter->addLayout(composerRow);
    layout->addWidget(composerFrame);

    connect(cancelReply, &QToolButton::clicked, this, [this]() {
        m_replyToId.clear();
        m_replyChatId.clear();
        m_replySender.clear();
        m_replyText.clear();
        updateReplyBanner();
        m_composer->setFocus();
    });
    connect(m_sendButton, &QPushButton::clicked, this,
            &ChatPage::sendComposerText);
    connect(m_composer, &QTextEdit::textChanged, this,
            &ChatPage::updateComposerState);

    return page;
}

QWidget *ChatPage::createEmptyArea()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(32, 32, 32, 32);
    layout->addStretch(1);

    auto *title = new QLabel(QStringLiteral("Чаты"), page);
    title->setAlignment(Qt::AlignCenter);
    title->setStyleSheet(QStringLiteral("font-size: 24px; font-weight: 600;"));
    layout->addWidget(title);

    auto *text = new QLabel(
        QStringLiteral("Выберите чат в списке слева или создайте новый, "
                       "чтобы написать сотруднику."),
        page);
    text->setAlignment(Qt::AlignCenter);
    text->setWordWrap(true);
    text->setStyleSheet(QStringLiteral("color: palette(mid);"));
    layout->addWidget(text);

    auto *button = new QPushButton(QStringLiteral("Новый чат"), page);
    button->setMinimumWidth(140);
    layout->addWidget(button, 0, Qt::AlignHCenter);
    layout->addStretch(1);

    connect(button, &QPushButton::clicked, this, &ChatPage::createNewChat);
    return page;
}

bool ChatPage::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_composer && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if ((keyEvent->key() == Qt::Key_Return
             || keyEvent->key() == Qt::Key_Enter)
            && !(keyEvent->modifiers() & Qt::ShiftModifier)) {
            sendComposerText();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ChatPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!m_active || m_currentChatId.isEmpty()) {
        return;
    }
    const qint64 seq = latestSeq(m_currentChatId);
    if (seq > 0) {
        markReadLocally(m_currentChatId, seq);
        scheduleMarkRead(m_currentChatId, seq);
    }
}

bool ChatPage::isActive() const
{
    return m_active;
}

QString ChatPage::currentChatId() const
{
    return m_currentChatId;
}

void ChatPage::start(const QJsonObject &user)
{
    if (m_active) {
        stop();
    }

    m_active = true;
    m_logoutRequested = false;
    m_syncInFlight = false;
    m_snapshotRequired = false;
    m_openNewChatAfterUsers = false;
    m_usersRequested = false;
    m_currentChatId.clear();
    m_replyToId.clear();
    m_replyChatId.clear();

    const UserSummary me = UserSummary::fromJson(user);
    m_currentUserId = me.id;
    if (m_currentUserId.isEmpty()) {
        m_currentUserId = user.value(QStringLiteral("user_id")).toString();
    }
    m_currentDisplayName = me.id.isEmpty() ? QString()
                                           : me.displayName();

    if (m_cache->isOpen()) {
        m_chats = m_cache->loadChats();
        m_users.clear();
        const QVector<UserSummary> cachedUsers = m_cache->loadUsers();
        for (const UserSummary &cachedUser : cachedUsers) {
            m_users.insert(cachedUser.id, cachedUser);
        }
        m_syncState = m_cache->loadSyncState();
    } else {
        showStatus(QStringLiteral(
                       "Локальный кэш недоступен: история не сохраняется."),
                   9000);
    }

    updateChatList();
    if (m_chats.isEmpty()) {
        m_contentStack->setCurrentWidget(m_emptyPage);
        updateChatHeader();
    }

    m_ws->setServerUrl(m_api->serverUrl());
    m_ws->open(m_api->accessToken());
    updateConnectionUi();

    requestChats();
    requestUsers();
}

void ChatPage::stop()
{
    m_active = false;
    m_logoutRequested = false;
    m_syncInFlight = false;
    m_snapshotRequired = false;
    m_openNewChatAfterUsers = false;
    m_usersRequested = false;

    if (m_ws) {
        m_ws->close();
    }
    if (m_retryTimer) {
        m_retryTimer->stop();
    }
    if (m_readTimer) {
        m_readTimer->stop();
    }

    m_chats.clear();
    m_messages.clear();
    m_hasMoreBefore.clear();
    m_users.clear();
    m_outbox.clear();
    m_inFlight.clear();
    m_pendingRead.clear();
    m_syncState = SyncState();
    m_currentUserId.clear();
    m_currentDisplayName.clear();
    m_currentChatId.clear();
    m_replyToId.clear();
    m_replyChatId.clear();
    m_replySender.clear();
    m_replyText.clear();

    if (m_chatList) {
        const QSignalBlocker blocker(m_chatList);
        m_chatList->clear();
    }
    if (m_messagesLayout) {
        while (QLayoutItem *item = m_messagesLayout->takeAt(0)) {
            if (QWidget *widget = item->widget()) {
                widget->deleteLater();
            }
            delete item;
        }
        m_messagesLayout->addStretch(1);
    }
    if (m_composer) {
        m_composer->clear();
    }
    if (m_contentStack) {
        m_contentStack->setCurrentWidget(m_emptyPage);
    }
    updateReplyBanner();
    updateChatHeader();
    updateConnectionUi();
    emit connectionStateChanged(QStringLiteral("Не в сети"));
}

void ChatPage::refresh()
{
    if (!m_active) {
        return;
    }
    requestChats();
    requestUsers();
    if (!m_currentChatId.isEmpty()) {
        m_api->listMessages(m_currentChatId, QString(), kMessagePageSize);
    }
    showStatus(QStringLiteral("Обновление…"), 2500);
}

void ChatPage::requestChats()
{
    if (m_active) {
        m_api->listChats(100);
    }
}

void ChatPage::requestUsers()
{
    if (m_active) {
        m_usersRequested = true;
        m_api->getUsers(QString(), 100);
    }
}

void ChatPage::createNewChat()
{
    if (!m_active) {
        return;
    }
    if (m_users.isEmpty()) {
        m_openNewChatAfterUsers = true;
        requestUsers();
        showStatus(QStringLiteral("Загрузка справочника сотрудников…"), 4000);
        return;
    }

    QVector<UserSummary> userList;
    userList.reserve(m_users.size());
    for (auto it = m_users.cbegin(); it != m_users.cend(); ++it) {
        userList.append(it.value());
    }
    NewChatDialog dialog(userList, m_currentUserId, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString userId = dialog.selectedUserId();
    if (userId.isEmpty()) {
        return;
    }
    showStatus(QStringLiteral("Создание личного чата…"), 4000);
    m_api->createDirectChat(userId);
}

void ChatPage::updateChatList()
{
    if (!m_chatList) {
        return;
    }

    std::sort(m_chats.begin(), m_chats.end(),
              [](const Chat &left, const Chat &right) {
                  if (left.pinned != right.pinned) {
                      return left.pinned;
                  }
                  if (left.pinned && right.pinned
                      && left.pinnedAtMs != right.pinnedAtMs) {
                      return left.pinnedAtMs > right.pinnedAtMs;
                  }
                  return left.sortTimestamp() > right.sortTimestamp();
              });

    const QString selectedId = m_currentChatId;
    QScrollBar *listScrollBar = m_chatList->verticalScrollBar();
    const int listScrollValue = listScrollBar ? listScrollBar->value() : 0;
    {
        const QSignalBlocker blocker(m_chatList);
        m_chatList->clear();
        for (const Chat &chat : m_chats) {
            auto *item = new QListWidgetItem(m_chatList);
            item->setData(ChatIdRole, chat.id);
            item->setData(TitleRole, chatTitle(chat));
            item->setData(PreviewRole, chatPreview(chat));
            item->setData(TimeRole,
                          formatListTime(chat.lastMessageAtMs > 0
                                             ? chat.lastMessageAtMs
                                             : chat.sortTimestamp()));
            item->setData(UnreadRole, chat.unreadCount);
            item->setData(PinnedRole, chat.pinned);
            QString tooltip = chatTitle(chat);
            if (chat.pinned) {
                tooltip += QStringLiteral("\nЗакреплённый чат");
            }
            if (chat.unreadCount > 0) {
                tooltip += QStringLiteral("\nНепрочитанных: %1")
                               .arg(chat.unreadCount);
            }
            item->setToolTip(tooltip);
        }
    }

    const bool empty = m_chats.isEmpty();
    m_chatList->setVisible(!empty);
    m_emptyChatsLabel->setVisible(empty);
    if (empty && !m_currentChatId.isEmpty()) {
        m_currentChatId.clear();
        m_contentStack->setCurrentWidget(m_emptyPage);
        updateChatHeader();
    }

    if (!empty) {
        int row = -1;
        for (int index = 0; index < m_chatList->count(); ++index) {
            if (m_chatList->item(index)->data(ChatIdRole).toString()
                == selectedId) {
                row = index;
                break;
            }
        }
        if (row < 0 && selectedId.isEmpty()) {
            row = 0;
        }

        if (row >= 0) {
            const QSignalBlocker blocker(m_chatList);
            m_chatList->setCurrentRow(row);
        } else if (!selectedId.isEmpty()) {
            m_currentChatId.clear();
            m_contentStack->setCurrentWidget(m_emptyPage);
        }
        if (listScrollBar) {
            listScrollBar->setValue(qMin(listScrollValue,
                                         listScrollBar->maximum()));
        }
    }

    if (!m_chats.isEmpty() && m_currentChatId.isEmpty()) {
        selectChat(m_chats.first().id);
    }
    updateChatHeader();
    updateComposerState();
}

void ChatPage::updateChatHeader()
{
    Chat *chat = findChat(m_currentChatId);
    if (!chat) {
        m_chatTitle->setText(QStringLiteral("Чат не выбран"));
        m_chatSubtitle->clear();
        m_pinButton->setEnabled(false);
        m_pinButton->setText(QStringLiteral("Закрепить"));
        return;
    }

    m_chatTitle->setText(chatTitle(*chat));
    m_chatSubtitle->setText(chatSubtitle(*chat));
    m_pinButton->setEnabled(true);
    m_pinButton->setText(chat->pinned ? QStringLiteral("Открепить")
                                      : QStringLiteral("Закрепить"));
}

void ChatPage::updateConnectionUi()
{
    if (!m_connectionLabel) {
        return;
    }

    QString text;
    QString color;
    switch (m_ws->state()) {
    case WsClient::State::Online:
        text = QStringLiteral("В сети");
        color = QStringLiteral("#2E7D32");
        break;
    case WsClient::State::Connecting:
        text = QStringLiteral("Подключение…");
        color = QStringLiteral("#A66A00");
        break;
    case WsClient::State::Reconnecting:
        text = QStringLiteral("Переподключение…");
        color = QStringLiteral("#A66A00");
        break;
    case WsClient::State::Disconnected:
    default:
        text = QStringLiteral("Нет соединения — доступен кэш");
        color = QStringLiteral("#B3261E");
        break;
    }

    if (m_snapshotRequired && m_ws->state() != WsClient::State::Online) {
        text += QStringLiteral(" · нужна полная синхронизация");
    }
    m_connectionLabel->setText(text);
    m_connectionLabel->setStyleSheet(QStringLiteral("color: %1;").arg(color));
    emit connectionStateChanged(text);
}

void ChatPage::updateReplyBanner()
{
    if (!m_replyBanner || !m_replyLabel) {
        return;
    }
    if (m_replyToId.isEmpty() || m_replyChatId != m_currentChatId) {
        m_replyBanner->hide();
        return;
    }
    m_replyLabel->setText(
        QStringLiteral("Ответ: %1 — %2").arg(m_replySender, m_replyText));
    m_replyBanner->show();
}

void ChatPage::updateComposerState()
{
    if (!m_sendButton || !m_composer) {
        return;
    }
    m_sendButton->setEnabled(m_active && !m_currentChatId.isEmpty()
                             && !m_composer->toPlainText().trimmed().isEmpty());
}

void ChatPage::selectChat(const QString &chatId)
{
    Chat *chat = findChat(chatId);
    if (!m_active || !chat) {
        return;
    }

    if (m_currentChatId != chatId) {
        m_replyToId.clear();
        m_replyChatId.clear();
        m_replySender.clear();
        m_replyText.clear();
    }
    m_currentChatId = chatId;
    m_contentStack->setCurrentWidget(m_conversationPage);

    for (int index = 0; index < m_chatList->count(); ++index) {
        if (m_chatList->item(index)->data(ChatIdRole).toString() == chatId) {
            const QSignalBlocker blocker(m_chatList);
            m_chatList->setCurrentRow(index);
            break;
        }
    }

    updateChatHeader();
    updateReplyBanner();

    if (!m_messages.contains(chatId) || m_messages.value(chatId).isEmpty()) {
        const QVector<Message> cached =
            m_cache->loadMessages(chatId, kMessagePageSize);
        if (!cached.isEmpty()) {
            m_messages[chatId] = cached;
            m_hasMoreBefore[chatId] = cached.size() >= kMessagePageSize;
        }
    }

    renderMessages(true);
    m_api->listMessages(chatId, QString(), kMessagePageSize);

    const qint64 seq = latestSeq(chatId);
    if (seq > 0 && isChatVisible(chatId)) {
        markReadLocally(chatId, seq);
        scheduleMarkRead(chatId, seq);
    }
    updateComposerState();
    m_composer->setFocus();
}

void ChatPage::loadOlderMessages()
{
    Chat *chat = findChat(m_currentChatId);
    if (!chat) {
        return;
    }

    const QVector<Message> &messages = m_messages.value(m_currentChatId);
    QString oldestId;
    qint64 oldestSeq = 0;
    for (const Message &message : messages) {
        if (message.seq <= 0 || message.id.isEmpty()) {
            continue;
        }
        if (oldestSeq == 0 || message.seq < oldestSeq) {
            oldestSeq = message.seq;
            oldestId = message.id;
        }
    }
    if (!oldestId.isEmpty()) {
        // Сначала отдаём более старую историю из локального кэша (работает
        // и без сети), затем подтягиваем страницу с сервера.
        const QVector<Message> cached = m_cache->loadMessages(
            m_currentChatId, kMessagePageSize, oldestSeq);
        if (!cached.isEmpty()) {
            for (const Message &message : cached) {
                upsertMessage(message);
            }
            renderMessages(false, true);
        }
        showStatus(QStringLiteral("Загрузка истории…"), 2000);
        m_api->listMessages(m_currentChatId, oldestId, kMessagePageSize);
    }
}

void ChatPage::renderMessages(bool scrollToBottom, bool preserveScroll)
{
    if (!m_messagesLayout || m_currentChatId.isEmpty()) {
        return;
    }

    QScrollBar *scrollBar = m_scrollArea->verticalScrollBar();
    const int oldMaximum = scrollBar->maximum();
    const int oldValue = scrollBar->value();
    const bool wasAtBottom =
        oldMaximum == 0 || oldValue >= oldMaximum - 40;

    while (QLayoutItem *item = m_messagesLayout->takeAt(0)) {
        if (QWidget *widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }

    const bool hasMore = m_hasMoreBefore.value(m_currentChatId, false);
    if (hasMore) {
        auto *loadOlder = new QPushButton(
            QStringLiteral("Показать более ранние сообщения"), m_messagesWidget);
        loadOlder->setFlat(true);
        loadOlder->setCursor(Qt::PointingHandCursor);
        loadOlder->setStyleSheet(
            QStringLiteral("color: palette(mid); padding: 4px;"));
        connect(loadOlder, &QPushButton::clicked, this,
                &ChatPage::loadOlderMessages);
        m_messagesLayout->addWidget(loadOlder, 0, Qt::AlignHCenter);
    }

    QVector<Message> messages = m_messages.value(m_currentChatId);
    std::sort(messages.begin(), messages.end(),
              [](const Message &left, const Message &right) {
                  if (left.seq != right.seq) {
                      return left.seq < right.seq;
                  }
                  return left.createdAtMs < right.createdAtMs;
              });

    QString lastOwnId;
    for (const Message &message : messages) {
        if (!message.isDeleted() && !message.senderId.isEmpty()
            && message.senderId == m_currentUserId
            && (message.type == QStringLiteral("text")
                || message.type == QStringLiteral("system"))) {
            lastOwnId = message.id;
        }
    }

    Chat *chat = findChat(m_currentChatId);
    if (messages.isEmpty()) {
        const QVector<PendingMessage> pending = m_outbox;
        bool hasPending = false;
        for (const PendingMessage &pendingMessage : pending) {
            if (pendingMessage.chatId == m_currentChatId) {
                hasPending = true;
                break;
            }
        }
        if (!hasPending) {
            auto *empty = new QLabel(
                QStringLiteral("Сообщений пока нет. Напишите первым."),
                m_messagesWidget);
            empty->setAlignment(Qt::AlignCenter);
            empty->setWordWrap(true);
            empty->setStyleSheet(
                QStringLiteral("color: palette(mid); padding: 24px;"));
            m_messagesLayout->addWidget(empty);
        }
    }

    for (const Message &message : messages) {
        const bool isLastOwn = message.id == lastOwnId && chat;
        QWidget *bubble =
            createMessageBubble(message, false, nullptr, isLastOwn);
        m_messagesLayout->addWidget(bubble);
    }

    QVector<PendingMessage> pendingMessages;
    for (const PendingMessage &pendingMessage : m_outbox) {
        if (pendingMessage.chatId == m_currentChatId) {
            pendingMessages.append(pendingMessage);
        }
    }
    std::sort(pendingMessages.begin(), pendingMessages.end(),
              [](const PendingMessage &left, const PendingMessage &right) {
                  return left.createdAtMs < right.createdAtMs;
              });
    for (const PendingMessage &pendingMessage : pendingMessages) {
        Message message;
        message.id = QStringLiteral("local:%1").arg(pendingMessage.clientMsgId);
        message.chatId = pendingMessage.chatId;
        message.text = pendingMessage.text;
        message.replyToId = pendingMessage.replyToId;
        message.senderId = m_currentUserId;
        message.createdAtMs = pendingMessage.createdAtMs;
        message.clientMsgId = pendingMessage.clientMsgId;
        QWidget *bubble =
            createMessageBubble(message, true, &pendingMessage, false);
        m_messagesLayout->addWidget(bubble);
    }

    m_messagesLayout->addStretch(1);

    QTimer::singleShot(0, this, [this, scrollToBottom, preserveScroll,
                                 wasAtBottom, oldMaximum, oldValue]() {
        if (!m_scrollArea) {
            return;
        }
        QScrollBar *bar = m_scrollArea->verticalScrollBar();
        if (scrollToBottom || wasAtBottom) {
            bar->setValue(bar->maximum());
        } else if (preserveScroll) {
            const int delta = bar->maximum() - oldMaximum;
            bar->setValue(qBound(0, oldValue + delta, bar->maximum()));
        }
    });
}

QWidget *ChatPage::createMessageBubble(const Message &message, bool pending,
                                       const PendingMessage *pendingMessage,
                                       bool isLastOwn)
{
    const Chat *chat = findChat(message.chatId);
    const bool own = message.senderId == m_currentUserId;
    const bool dark = palette().color(QPalette::Window).lightness() < 128;

    if (message.type == QStringLiteral("system")) {
        auto *systemLabel = new QLabel(message.text, m_messagesWidget);
        systemLabel->setAlignment(Qt::AlignCenter);
        systemLabel->setWordWrap(true);
        systemLabel->setStyleSheet(
            QStringLiteral("color: palette(mid); font-size: 11px; "
                           "padding: 2px 12px;"));
        return systemLabel;
    }

    auto *row = new QWidget(m_messagesWidget);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(0);

    auto *bubble = new QFrame(row);
    bubble->setObjectName(QStringLiteral("bubble"));
    bubble->setMaximumWidth(600);
    bubble->setContextMenuPolicy(Qt::CustomContextMenu);

    const QString backgroundColor = own
        ? (dark ? QStringLiteral("#214C70") : QStringLiteral("#DCEBFF"))
        : (dark ? QStringLiteral("#2C2C2C") : QStringLiteral("#F1F3F5"));
    const QString textColor = dark ? QStringLiteral("#F2F2F2")
                                   : QStringLiteral("#1B1B1B");
    const QString metaColor = dark ? QStringLiteral("#B9C4CF")
                                   : QStringLiteral("#5F6B76");
    const QString replyColor = dark ? QStringLiteral("#8FB7DD")
                                    : QStringLiteral("#3D6592");
    bubble->setStyleSheet(
        QStringLiteral(
            "QFrame#bubble { background-color: %1; border-radius: 10px; }"
            "QLabel { color: %2; background: transparent; }"
            "QLabel#sender { color: %3; font-size: 11px; font-weight: 600; }"
            "QLabel#reply { color: %4; font-size: 11px; "
            "border-left: 2px solid %4; padding-left: 6px; }"
            "QLabel#meta { color: %5; font-size: 10px; }")
            .arg(backgroundColor, textColor, replyColor, replyColor,
                 metaColor));

    auto *contentLayout = new QVBoxLayout(bubble);
    contentLayout->setContentsMargins(10, 7, 10, 6);
    contentLayout->setSpacing(3);

    if (!own && chat && chat->type != QStringLiteral("direct")
        && chat->type != QStringLiteral("saved")) {
        auto *sender = new QLabel(senderName(message.senderId), bubble);
        sender->setObjectName(QStringLiteral("sender"));
        sender->setContextMenuPolicy(Qt::NoContextMenu);
        contentLayout->addWidget(sender);
    }

    if (!message.replyToId.isEmpty()) {
        QString replyText;
        if (const Message *parent = findMessage(message.chatId, message.replyToId)) {
            replyText = QStringLiteral("В ответ на %1: %2")
                            .arg(senderName(parent->senderId),
                                 messagePreviewText(*parent, 90));
        } else {
            replyText = QStringLiteral("Ответ на сообщение");
        }
        auto *reply = new QLabel(replyText, bubble);
        reply->setObjectName(QStringLiteral("reply"));
        reply->setWordWrap(true);
        reply->setContextMenuPolicy(Qt::NoContextMenu);
        contentLayout->addWidget(reply);
    }

    QString bodyText;
    if (message.isDeleted()) {
        bodyText = QStringLiteral("Сообщение удалено");
    } else {
        bodyText = message.text;
        if (message.attachmentCount > 0) {
            if (!bodyText.isEmpty()) {
                bodyText += QLatin1Char('\n');
            }
            bodyText += QStringLiteral("[вложение]");
        }
        if (bodyText.isEmpty()) {
            bodyText = QStringLiteral("(пустое сообщение)");
        }
    }

    auto *body = new QLabel(bodyText, bubble);
    body->setWordWrap(true);
    body->setTextFormat(Qt::PlainText);
    body->setTextInteractionFlags(Qt::TextSelectableByMouse);
    body->setContextMenuPolicy(Qt::NoContextMenu);
    if (message.isDeleted()) {
        body->setStyleSheet(QStringLiteral("font-style: italic;"));
    } else if (message.attachmentCount > 0) {
        body->setToolTip(QStringLiteral("Просмотр файлов появится позже"));
    }
    contentLayout->addWidget(body);

    QString meta = formatMessageTime(message.createdAtMs);
    if (message.editedAtMs > 0 && !message.isDeleted()) {
        meta += QStringLiteral(" · изменено");
    }
    if (pending && pendingMessage) {
        if (pendingMessage->permanentFailure) {
            meta += QStringLiteral(" · не отправлено: ")
                + pendingMessage->lastError;
        } else if (pendingMessage->attempts > 0) {
            meta += QStringLiteral(" · повтор отправки…");
        } else {
            meta += QStringLiteral(" · отправка…");
        }
    } else if (own && isLastOwn && chat) {
        const QString readState = readStateFor(*chat, message);
        if (!readState.isEmpty()) {
            meta += QStringLiteral(" · ") + readState;
        }
    }

    auto *metaLabel = new QLabel(meta, bubble);
    metaLabel->setObjectName(QStringLiteral("meta"));
    metaLabel->setWordWrap(true);
    metaLabel->setContextMenuPolicy(Qt::NoContextMenu);
    contentLayout->addWidget(metaLabel);

    if (own) {
        rowLayout->addStretch(1);
        rowLayout->addWidget(bubble);
    } else {
        rowLayout->addWidget(bubble);
        rowLayout->addStretch(1);
    }

    connect(bubble, &QWidget::customContextMenuRequested, this,
            [this, bubble, message, pending, pendingMessage](const QPoint &) {
                QMenu menu(bubble);
                QAction *replyAction =
                    menu.addAction(QStringLiteral("Ответить"));
                replyAction->setEnabled(!pending);
                QAction *copyAction = menu.addAction(QStringLiteral("Копировать текст"));
                copyAction->setEnabled(!message.text.isEmpty());
                QAction *retryAction = nullptr;
                QAction *deleteAction = nullptr;
                if (pending && pendingMessage) {
                    menu.addSeparator();
                    retryAction = menu.addAction(
                        QStringLiteral("Повторить отправку"));
                    deleteAction = menu.addAction(
                        QStringLiteral("Удалить из очереди"));
                }
                QAction *chosen = menu.exec(QCursor::pos());
                if (!chosen) {
                    return;
                }
                if (chosen == replyAction) {
                    showReplyFor(message);
                } else if (chosen == copyAction) {
                    copyMessageText(message.text);
                } else if (retryAction && chosen == retryAction) {
                    retryPendingMessage(message.clientMsgId);
                } else if (deleteAction && chosen == deleteAction) {
                    deletePendingMessage(message.clientMsgId);
                }
            });

    return row;
}

void ChatPage::showReplyFor(const Message &message)
{
    if (message.chatId != m_currentChatId) {
        return;
    }
    m_replyToId = message.id;
    m_replyChatId = message.chatId;
    m_replySender = senderName(message.senderId);
    m_replyText = messagePreviewText(message, 100);
    updateReplyBanner();
    m_composer->setFocus();
}

void ChatPage::copyMessageText(const QString &text)
{
    if (!text.isEmpty()) {
        QApplication::clipboard()->setText(text);
    }
}

void ChatPage::sendComposerText()
{
    if (!m_active || m_currentChatId.isEmpty() || !m_composer) {
        return;
    }
    const QString text = m_composer->toPlainText();
    if (text.trimmed().isEmpty()) {
        return;
    }
    if (text.size() > kMessageTextLimit) {
        showStatus(QStringLiteral("Сообщение слишком длинное (максимум %1 символов).")
                       .arg(kMessageTextLimit),
                   7000);
        return;
    }

    const QString replyToId = m_replyChatId == m_currentChatId ? m_replyToId
                                                              : QString();
    m_composer->clear();
    m_replyToId.clear();
    m_replyChatId.clear();
    m_replySender.clear();
    m_replyText.clear();
    updateReplyBanner();
    queueMessage(text, replyToId);
}

void ChatPage::queueMessage(const QString &text, const QString &replyToId)
{
    PendingMessage pending;
    pending.clientMsgId =
        QUuid::createUuid().toString(QUuid::WithoutBraces);
    pending.chatId = m_currentChatId;
    pending.text = text;
    pending.replyToId = replyToId;
    pending.createdAtMs = QDateTime::currentMSecsSinceEpoch();
    m_outbox.append(pending);

    updateChatList();
    renderMessages(true);
    if (!m_retryTimer->isActive()) {
        m_retryTimer->start();
    }
    attemptSend(pending.clientMsgId);
}

void ChatPage::attemptSend(const QString &clientMsgId)
{
    if (!m_active || clientMsgId.isEmpty() || m_inFlight.contains(clientMsgId)) {
        return;
    }
    const PendingMessage *pending = nullptr;
    for (const PendingMessage &candidate : m_outbox) {
        if (candidate.clientMsgId == clientMsgId) {
            pending = &candidate;
            break;
        }
    }
    if (!pending || pending->permanentFailure) {
        return;
    }

    if (!m_api->hasSession()) {
        PendingMessage *mutablePending = nullptr;
        for (PendingMessage &candidate : m_outbox) {
            if (candidate.clientMsgId == clientMsgId) {
                mutablePending = &candidate;
                break;
            }
        }
        if (mutablePending) {
            mutablePending->lastError =
                QStringLiteral("нет активной сессии");
            mutablePending->nextAttemptMs =
                QDateTime::currentMSecsSinceEpoch() + 5000;
        }
        return;
    }

    m_inFlight.insert(clientMsgId);
    m_api->sendMessage(pending->chatId, pending->text, clientMsgId,
                       pending->replyToId);
}

void ChatPage::processOutbox()
{
    if (!m_active) {
        m_retryTimer->stop();
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QStringList due;
    for (const PendingMessage &pending : m_outbox) {
        if (!pending.permanentFailure && !m_inFlight.contains(pending.clientMsgId)
            && pending.nextAttemptMs <= now) {
            due.append(pending.clientMsgId);
        }
    }
    for (const QString &clientMsgId : due) {
        attemptSend(clientMsgId);
    }

    bool hasRetryable = false;
    for (const PendingMessage &pending : m_outbox) {
        if (!pending.permanentFailure) {
            hasRetryable = true;
            break;
        }
    }
    if (m_outbox.isEmpty() || !hasRetryable) {
        m_retryTimer->stop();
    }
}

void ChatPage::removePendingMessage(const QString &clientMsgId)
{
    if (clientMsgId.isEmpty()) {
        return;
    }
    m_inFlight.remove(clientMsgId);
    for (int index = m_outbox.size() - 1; index >= 0; --index) {
        if (m_outbox.at(index).clientMsgId == clientMsgId) {
            m_outbox.removeAt(index);
        }
    }
    if (m_outbox.isEmpty()) {
        m_retryTimer->stop();
    }
}

void ChatPage::retryPendingMessage(const QString &clientMsgId)
{
    for (PendingMessage &pending : m_outbox) {
        if (pending.clientMsgId == clientMsgId) {
            pending.permanentFailure = false;
            pending.attempts = 0;
            pending.nextAttemptMs = 0;
            pending.lastError.clear();
            break;
        }
    }
    renderMessages(false);
    if (!m_retryTimer->isActive()) {
        m_retryTimer->start();
    }
    attemptSend(clientMsgId);
}

void ChatPage::deletePendingMessage(const QString &clientMsgId)
{
    removePendingMessage(clientMsgId);
    updateChatList();
    renderMessages(false);
}

void ChatPage::scheduleMarkRead(const QString &chatId, qint64 seq)
{
    if (!m_active || chatId.isEmpty() || seq <= 0) {
        return;
    }
    m_pendingRead[chatId] = qMax(m_pendingRead.value(chatId), seq);
    m_readTimer->start();
}

void ChatPage::flushMarkRead()
{
    if (!m_active) {
        m_pendingRead.clear();
        return;
    }
    const auto pending = m_pendingRead;
    m_pendingRead.clear();
    for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
        m_api->markRead(it.key(), it.value());
    }
}

void ChatPage::markReadLocally(const QString &chatId, qint64 seq)
{
    Chat *chat = findChat(chatId);
    if (!chat || seq <= 0) {
        return;
    }

    bool changed = false;
    if (seq > chat->lastReadSeq) {
        chat->lastReadSeq = seq;
        changed = true;
    }
    if (chat->unreadCount != 0) {
        chat->unreadCount = 0;
        changed = true;
    }
    for (ChatMember &member : chat->members) {
        if (member.userId == m_currentUserId && seq > member.lastReadSeq) {
            member.lastReadSeq = seq;
            changed = true;
        }
    }
    if (changed) {
        m_cache->saveChat(*chat);
        updateChatList();
    }
}

bool ChatPage::isChatVisible(const QString &chatId) const
{
    return m_active && chatId == m_currentChatId && isVisible()
        && m_contentStack
        && m_contentStack->currentWidget() == m_conversationPage;
}

void ChatPage::handleChatsReceived(const QVector<Chat> &chats, bool hasMore,
                                   const QString &)
{
    if (!m_active) {
        return;
    }

    QSet<QString> remoteIds;
    for (const Chat &remoteChat : chats) {
        remoteIds.insert(remoteChat.id);
        upsertChat(remoteChat, false);
    }

    if (!hasMore) {
        for (int index = m_chats.size() - 1; index >= 0; --index) {
            const QString id = m_chats.at(index).id;
            if (!remoteIds.contains(id) && !id.isEmpty()) {
                m_chats.removeAt(index);
                m_messages.remove(id);
                m_hasMoreBefore.remove(id);
                m_cache->removeChat(id);
                if (m_currentChatId == id) {
                    m_currentChatId.clear();
                    m_contentStack->setCurrentWidget(m_emptyPage);
                }
            }
        }
    }

    m_cache->saveChats(m_chats);
    updateChatList();
    updateChatHeader();
}

void ChatPage::handleChatCreated(const Chat &chat)
{
    if (!m_active) {
        return;
    }
    upsertChat(chat, false);
    if (const Chat *stored = findChat(chat.id)) {
        m_cache->saveChat(*stored);
    }
    updateChatList();
    selectChat(chat.id);
}

void ChatPage::handleMessagesReceived(const QString &chatId,
                                      const QString &beforeId,
                                      const QVector<Message> &messages,
                                      bool hasMore)
{
    if (!m_active || chatId.isEmpty()) {
        return;
    }

    Chat &chat = ensureChat(chatId);
    if (chat.id.isEmpty()) {
        chat.id = chatId;
    }

    m_cache->saveMessages(messages);

    Message newest = chat.lastMessage;
    bool hasNewest = chat.hasLastMessage;
    for (const Message &message : messages) {
        upsertMessage(message);
        if (!hasNewest || message.seq >= newest.seq) {
            newest = message;
            hasNewest = true;
        }
    }
    if (hasNewest) {
        chat.lastMessage = newest;
        chat.hasLastMessage = true;
        chat.lastMessageAtMs = newest.createdAtMs;
        m_cache->saveChat(chat);
    }

    if (beforeId.isEmpty()) {
        m_hasMoreBefore[chatId] = hasMore;
    } else {
        m_hasMoreBefore[chatId] = hasMore;
    }

    if (chatId == m_currentChatId) {
        renderMessages(beforeId.isEmpty(), !beforeId.isEmpty());
        if (chatId == m_currentChatId && isChatVisible(chatId)) {
            const qint64 seq = latestSeq(chatId);
            if (seq > 0) {
                markReadLocally(chatId, seq);
                scheduleMarkRead(chatId, seq);
            }
        }
    }
    updateChatList();
}

void ChatPage::handleMessageSent(const QString &chatId,
                                 const Message &message,
                                 const QString &clientMsgId)
{
    if (!m_active) {
        return;
    }
    removePendingMessage(clientMsgId);
    upsertMessage(message);
    m_cache->saveMessage(message);

    Chat *chat = findChat(chatId);
    if (!chat) {
        Chat newChat;
        newChat.id = chatId;
        upsertChat(newChat, false);
        chat = findChat(chatId);
    }
    if (chat) {
        if (!chat->hasLastMessage || message.seq >= chat->lastMessage.seq) {
            chat->lastMessage = message;
            chat->hasLastMessage = true;
            chat->lastMessageAtMs = message.createdAtMs;
        }
        m_cache->saveChat(*chat);
    }

    if (chatId == m_currentChatId) {
        renderMessages(true);
        const qint64 seq = latestSeq(chatId);
        if (seq > 0) {
            markReadLocally(chatId, seq);
            scheduleMarkRead(chatId, seq);
        }
    }
    updateChatList();
}

void ChatPage::handleChatRead(const QString &chatId, qint64 lastReadSeq)
{
    if (!m_active) {
        return;
    }
    Chat *chat = findChat(chatId);
    if (!chat) {
        return;
    }
    if (lastReadSeq > chat->lastReadSeq) {
        chat->lastReadSeq = lastReadSeq;
    }
    for (ChatMember &member : chat->members) {
        if (member.userId == m_currentUserId
            && lastReadSeq > member.lastReadSeq) {
            member.lastReadSeq = lastReadSeq;
        }
    }
    if (lastReadSeq >= latestSeq(chatId)) {
        chat->unreadCount = 0;
    }
    m_cache->saveChat(*chat);
    updateChatList();
    if (chatId == m_currentChatId) {
        renderMessages(false);
    }
}

void ChatPage::handleChatPinned(const QString &chatId, qint64 pinnedAtMs,
                                int)
{
    if (!m_active) {
        return;
    }
    Chat *chat = findChat(chatId);
    if (!chat) {
        requestChats();
        return;
    }
    chat->pinned = true;
    chat->pinnedAtMs = pinnedAtMs;
    m_cache->saveChat(*chat);
    updateChatList();
    updateChatHeader();
}

void ChatPage::handleChatUnpinned(const QString &chatId)
{
    if (!m_active) {
        return;
    }
    Chat *chat = findChat(chatId);
    if (!chat) {
        return;
    }
    chat->pinned = false;
    chat->pinnedAtMs = 0;
    m_cache->saveChat(*chat);
    updateChatList();
    updateChatHeader();
}

void ChatPage::handleUsersReceived(const QVector<UserSummary> &users, bool)
{
    if (!m_active) {
        return;
    }
    for (const UserSummary &user : users) {
        if (user.isValid()) {
            m_users.insert(user.id, user);
            for (Chat &chat : m_chats) {
                for (ChatMember &member : chat.members) {
                    if (member.userId == user.id) {
                        member.user = user;
                    }
                }
            }
        }
    }
    QVector<UserSummary> userList;
    userList.reserve(m_users.size());
    for (auto it = m_users.cbegin(); it != m_users.cend(); ++it) {
        userList.append(it.value());
    }
    m_cache->saveUsers(userList);
    m_cache->saveChats(m_chats);
    updateChatList();
    updateChatHeader();
    if (!m_currentChatId.isEmpty()) {
        renderMessages(false);
    }

    if (m_openNewChatAfterUsers) {
        m_openNewChatAfterUsers = false;
        if (m_users.isEmpty()) {
            showStatus(QStringLiteral("Сотрудники не найдены или недоступны."),
                       7000);
        } else {
            createNewChat();
        }
    }
}

void ChatPage::handleSyncReceived(const SyncResult &result)
{
    if (!m_active) {
        return;
    }
    m_syncInFlight = false;
    const qint64 previousSeq = m_syncState.lastSeq;
    if (!result.serverEpoch.isEmpty()) {
        m_syncState.serverEpoch = result.serverEpoch;
    }
    for (const EventEnvelope &event : result.events) {
        applyEvent(event, true);
    }
    if (result.nextSeq > m_syncState.lastSeq) {
        m_syncState.lastSeq = result.nextSeq;
    }
    saveSyncState();
    m_snapshotRequired = false;
    updateConnectionUi();

    if (result.hasMore && result.nextSeq > previousSeq) {
        requestSync();
    }
}

void ChatPage::handleSendMessageFailed(const QString &, const QString &clientMsgId,
                                       const QString &message, bool retryable)
{
    if (!m_active) {
        return;
    }
    m_inFlight.remove(clientMsgId);

    PendingMessage *pending = nullptr;
    for (PendingMessage &candidate : m_outbox) {
        if (candidate.clientMsgId == clientMsgId) {
            pending = &candidate;
            break;
        }
    }
    if (!pending) {
        return;
    }

    pending->lastError = message;
    if (retryable) {
        ++pending->attempts;
        static const int retryDelays[] = {2, 5, 10, 30, 60};
        const int index = qBound(
            0, pending->attempts - 1,
            static_cast<int>(sizeof(retryDelays) / sizeof(retryDelays[0])) - 1);
        pending->nextAttemptMs = QDateTime::currentMSecsSinceEpoch()
            + retryDelays[index] * 1000;
        if (!m_retryTimer->isActive()) {
            m_retryTimer->start();
        }
        showStatus(QStringLiteral("Сообщение не отправлено, повтор: ") + message,
                   5000);
    } else {
        pending->permanentFailure = true;
        pending->nextAttemptMs = 0;
        showStatus(QStringLiteral("Сообщение не отправлено: ") + message, 8000);
    }

    if (m_currentChatId == pending->chatId) {
        renderMessages(false);
    }
    updateChatList();
}

void ChatPage::handleRequestFailed(const QString &operation,
                                   const QString &message,
                                   const QString &code, int httpStatus)
{
    if (!m_active) {
        return;
    }
    if (operation == QStringLiteral("health")
        || operation == QStringLiteral("login")
        || operation == QStringLiteral("me")
        || operation == QStringLiteral("logout")
        || operation == QStringLiteral("sendMessage")) {
        return;
    }

    if (operation == QStringLiteral("sync")) {
        m_syncInFlight = false;
        if (code == QStringLiteral("SNAPSHOT_REQUIRED")) {
            recoverFromSnapshotRequired();
            return;
        }
    }

    if (operation == QStringLiteral("getUsers") && m_openNewChatAfterUsers) {
        m_openNewChatAfterUsers = false;
        showStatus(QStringLiteral("Не удалось загрузить сотрудников: ") + message,
                   8000);
        return;
    }

    const bool connectionProblem =
        code == QStringLiteral("NETWORK") || httpStatus >= 500;
    showStatus((connectionProblem ? QStringLiteral("Нет связи с сервером: ")
                                  : QStringLiteral("Ошибка: "))
                   + message,
               connectionProblem ? 6000 : 8000);
}

void ChatPage::handleUnauthorized(const QString &)
{
    if (!m_active || m_logoutRequested) {
        return;
    }
    m_logoutRequested = true;
    m_ws->close();
    emit logoutRequested(QStringLiteral("Сессия истекла. Войдите снова."));
}

void ChatPage::handleWsStateChanged(WsClient::State state)
{
    updateConnectionUi();
    if (state == WsClient::State::Online) {
        processOutbox();
    }
}

void ChatPage::handleWsHello(qint64 serverSeq, const QString &serverEpoch,
                             const QString &)
{
    if (!m_active) {
        return;
    }

    const QString epoch = serverEpoch.trimmed();
    if (!m_syncState.serverEpoch.isEmpty() && !epoch.isEmpty()
        && m_syncState.serverEpoch != epoch) {
        m_cache->clearChatData();
        m_chats.clear();
        m_messages.clear();
        m_hasMoreBefore.clear();
        m_currentChatId.clear();
        m_syncState.serverEpoch = epoch;
        m_syncState.lastSeq = serverSeq;
        m_snapshotRequired = false;
        saveSyncState();
        updateChatList();
        m_contentStack->setCurrentWidget(m_emptyPage);
        updateChatHeader();
        requestChats();
        requestUsers();
        showStatus(QStringLiteral(
                       "Сервер пересоздан (изменился epoch). Локальный кэш очищен, "
                       "данные загружаются заново."),
                   10000);
        return;
    }

    if (m_syncState.lastSeq <= 0) {
        if (m_syncState.serverEpoch.isEmpty() && !epoch.isEmpty()) {
            m_syncState.serverEpoch = epoch;
        }
        m_syncState.lastSeq = serverSeq;
        saveSyncState();
        return;
    }

    if (!epoch.isEmpty() && m_syncState.serverEpoch.isEmpty()) {
        m_syncState.serverEpoch = epoch;
    }

    if (serverSeq < m_syncState.lastSeq) {
        m_syncState.lastSeq = serverSeq;
        saveSyncState();
        requestChats();
        showStatus(QStringLiteral(
                       "Состояние синхронизации сервера изменилось. "
                       "Список чатов обновлён."),
                   8000);
        return;
    }

    if (serverSeq > m_syncState.lastSeq) {
        requestSync();
    }
}

void ChatPage::handleWsEvent(const QString &eventType, qint64 seq,
                             const QJsonObject &data, const QString &ts)
{
    if (!m_active) {
        return;
    }
    EventEnvelope event;
    event.type = eventType;
    event.seq = seq;
    event.data = data;
    event.ts = ts;
    applyEvent(event, false);
}

void ChatPage::handleWsAuthFailure(const QString &reason, bool)
{
    if (!m_active || m_logoutRequested) {
        return;
    }
    m_logoutRequested = true;
    m_ws->close();
    emit logoutRequested(reason);
}

void ChatPage::requestSync()
{
    if (!m_active || m_syncInFlight || m_syncState.lastSeq <= 0) {
        return;
    }
    m_syncInFlight = true;
    m_api->sync(m_syncState.lastSeq, m_syncState.serverEpoch);
}

void ChatPage::saveSyncState()
{
    m_cache->saveSyncState(m_syncState);
}

void ChatPage::applyEvent(const EventEnvelope &event, bool fromSync)
{
    if (event.type.isEmpty()) {
        return;
    }

    bool gap = false;
    if (!fromSync && event.seq > 0 && m_syncState.lastSeq > 0
        && event.seq > m_syncState.lastSeq + 1 && !m_syncInFlight
        && !m_snapshotRequired) {
        gap = true;
        requestSync();
    }

    if (event.type == QStringLiteral("message.created")) {
        applyMessageCreated(event.data);
    } else if (event.type == QStringLiteral("message.updated")) {
        applyMessageUpdated(event.data);
    } else if (event.type == QStringLiteral("message.deleted")) {
        applyMessageDeleted(event.data);
    } else if (event.type == QStringLiteral("chat.created")) {
        applyChatCreated(event.data);
    } else if (event.type == QStringLiteral("chat.updated")) {
        applyChatUpdated(event.data);
    } else if (event.type == QStringLiteral("chat.member_added")) {
        applyChatMemberChanged(event.data, true);
    } else if (event.type == QStringLiteral("chat.member_removed")) {
        applyChatMemberChanged(event.data, false);
    } else if (event.type == QStringLiteral("chat.pinned")) {
        applyChatPinned(event.data, true);
    } else if (event.type == QStringLiteral("chat.unpinned")) {
        applyChatPinned(event.data, false);
    } else if (event.type == QStringLiteral("read.updated")) {
        applyReadUpdated(event.data);
    }

    if (event.seq > 0 && (fromSync || !gap)) {
        if (event.seq > m_syncState.lastSeq) {
            m_syncState.lastSeq = event.seq;
        }
        saveSyncState();
    }
}

void ChatPage::applyMessageCreated(const QJsonObject &data)
{
    const QJsonObject object =
        data.value(QStringLiteral("message")).toObject();
    if (object.isEmpty()) {
        return;
    }
    Message message = Message::fromJson(object);
    if (message.id.isEmpty() || message.chatId.isEmpty()) {
        return;
    }

    Chat *chat = findChat(message.chatId);
    if (!chat) {
        Chat placeholder;
        placeholder.id = message.chatId;
        m_chats.append(placeholder);
        chat = findChat(message.chatId);
        requestChats();
    }
    if (!chat) {
        return;
    }

    upsertMessage(message);
    m_cache->saveMessage(message);

    const bool own = !message.senderId.isEmpty()
        && message.senderId == m_currentUserId;
    if (!chat->hasLastMessage || message.seq >= chat->lastMessage.seq) {
        chat->lastMessage = message;
        chat->hasLastMessage = true;
        chat->lastMessageAtMs = message.createdAtMs;
    }

    if (!own) {
        if (isChatVisible(message.chatId)) {
            const qint64 seq = latestSeq(message.chatId);
            markReadLocally(message.chatId, seq);
            scheduleMarkRead(message.chatId, seq);
        } else {
            ++chat->unreadCount;
        }
    }
    m_cache->saveChat(*chat);

    updateChatList();
    if (message.chatId == m_currentChatId) {
        renderMessages(own);
        if (isChatVisible(message.chatId)) {
            const qint64 seq = latestSeq(message.chatId);
            if (seq > 0) {
                markReadLocally(message.chatId, seq);
                scheduleMarkRead(message.chatId, seq);
            }
        }
    }
}

void ChatPage::applyMessageUpdated(const QJsonObject &data)
{
    const QJsonObject object =
        data.value(QStringLiteral("message")).toObject();
    if (object.isEmpty()) {
        return;
    }
    const Message updated = Message::fromJson(object);
    if (updated.id.isEmpty()) {
        return;
    }

    Message *existing = findMessage(updated.chatId, updated.id);
    if (existing) {
        *existing = updated;
    } else {
        upsertMessage(updated);
    }
    m_cache->saveMessage(updated);

    Chat *chat = findChat(updated.chatId);
    if (chat && chat->hasLastMessage && chat->lastMessage.id == updated.id) {
        chat->lastMessage = updated;
        m_cache->saveChat(*chat);
    }
    if (updated.chatId == m_currentChatId) {
        renderMessages(false);
    }
    updateChatList();
}

void ChatPage::applyMessageDeleted(const QJsonObject &data)
{
    const QString messageId =
        data.value(QStringLiteral("message_id")).toString();
    const QString chatId = data.value(QStringLiteral("chat_id")).toString();
    if (messageId.isEmpty() || chatId.isEmpty()) {
        return;
    }
    const qint64 deletedAt = parseIsoTimestamp(
        data.value(QStringLiteral("deleted_at")).toString());
    Message *message = findMessage(chatId, messageId);
    if (message) {
        message->deletedAtMs = deletedAt > 0
            ? deletedAt
            : QDateTime::currentMSecsSinceEpoch();
        message->text.clear();
    }
    m_cache->tombstoneMessage(messageId, deletedAt > 0
                                         ? deletedAt
                                         : QDateTime::currentMSecsSinceEpoch());

    Chat *chat = findChat(chatId);
    if (chat && chat->hasLastMessage && chat->lastMessage.id == messageId) {
        chat->lastMessage.deletedAtMs = deletedAt > 0
            ? deletedAt
            : QDateTime::currentMSecsSinceEpoch();
        chat->lastMessage.text.clear();
        m_cache->saveChat(*chat);
    }
    if (chatId == m_currentChatId) {
        renderMessages(false);
    }
    updateChatList();
}

void ChatPage::applyChatCreated(const QJsonObject &data)
{
    const QJsonObject object = data.value(QStringLiteral("chat")).toObject();
    if (object.isEmpty()) {
        return;
    }
    Chat chat = Chat::fromEventJson(object);
    if (chat.id.isEmpty()) {
        return;
    }
    upsertChat(chat, true);
    if (const Chat *stored = findChat(chat.id)) {
        m_cache->saveChat(*stored);
    }
    updateChatList();
    if (chat.id == m_currentChatId) {
        updateChatHeader();
    }
}

void ChatPage::applyChatUpdated(const QJsonObject &data)
{
    const QJsonObject object = data.value(QStringLiteral("chat")).toObject();
    if (object.isEmpty()) {
        return;
    }
    Chat updated = Chat::fromEventJson(object);
    if (updated.id.isEmpty()) {
        return;
    }
    Chat *existing = findChat(updated.id);
    if (!existing) {
        upsertChat(updated, true);
        if (const Chat *stored = findChat(updated.id)) {
            m_cache->saveChat(*stored);
        }
        updateChatList();
        return;
    }
    if (!updated.title.isEmpty()) {
        existing->title = updated.title;
    }
    if (!updated.type.isEmpty()) {
        existing->type = updated.type;
    }
    if (!updated.ownerId.isEmpty()) {
        existing->ownerId = updated.ownerId;
    }
    if (!updated.members.isEmpty()) {
        existing->members = updated.members;
    }
    if (updated.updatedAtMs > 0) {
        existing->updatedAtMs = updated.updatedAtMs;
    }
    if (updated.lastMessageAtMs > 0) {
        existing->lastMessageAtMs = updated.lastMessageAtMs;
    }
    if (object.value(QStringLiteral("pinned")).isBool()) {
        existing->pinned = updated.pinned;
    }
    m_cache->saveChat(*existing);
    updateChatList();
    if (updated.id == m_currentChatId) {
        updateChatHeader();
        renderMessages(false);
    }
}

void ChatPage::applyChatMemberChanged(const QJsonObject &data, bool added)
{
    const QString chatId = data.value(QStringLiteral("chat_id")).toString();
    const QString userId = data.value(QStringLiteral("user_id")).toString();
    if (chatId.isEmpty() || userId.isEmpty()) {
        return;
    }

    if (userId == m_currentUserId) {
        if (added) {
            requestChats();
        } else {
            removeChat(chatId);
        }
        return;
    }

    Chat *chat = findChat(chatId);
    if (!chat) {
        return;
    }
    if (added) {
        bool exists = false;
        for (const ChatMember &member : chat->members) {
            if (member.userId == userId) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            ChatMember member;
            member.userId = userId;
            member.role = QStringLiteral("member");
            if (data.value(QStringLiteral("user")).isObject()) {
                member.user = UserSummary::fromJson(
                    data.value(QStringLiteral("user")).toObject());
                m_users.insert(member.user.id, member.user);
            }
            chat->members.append(member);
        }
    } else {
        for (int index = chat->members.size() - 1; index >= 0; --index) {
            if (chat->members.at(index).userId == userId) {
                chat->members.removeAt(index);
            }
        }
    }
    m_cache->saveChat(*chat);
    updateChatList();
    if (chatId == m_currentChatId) {
        updateChatHeader();
        renderMessages(false);
    }
}

void ChatPage::applyChatPinned(const QJsonObject &data, bool pinned)
{
    const QString chatId = data.value(QStringLiteral("chat_id")).toString();
    const QString userId = data.value(QStringLiteral("user_id")).toString();
    if (chatId.isEmpty()) {
        return;
    }
    if (!userId.isEmpty() && userId != m_currentUserId) {
        return;
    }
    Chat *chat = findChat(chatId);
    if (!chat) {
        requestChats();
        return;
    }
    chat->pinned = pinned;
    chat->pinnedAtMs = pinned
        ? parseIsoTimestamp(data.value(QStringLiteral("pinned_at")).toString())
        : 0;
    if (pinned && chat->pinnedAtMs == 0) {
        chat->pinnedAtMs = QDateTime::currentMSecsSinceEpoch();
    }
    m_cache->saveChat(*chat);
    updateChatList();
    if (chatId == m_currentChatId) {
        updateChatHeader();
    }
}

void ChatPage::applyReadUpdated(const QJsonObject &data)
{
    const QString chatId = data.value(QStringLiteral("chat_id")).toString();
    const QString userId = data.value(QStringLiteral("user_id")).toString();
    const qint64 lastReadSeq = static_cast<qint64>(
        data.value(QStringLiteral("last_read_seq")).toDouble());
    if (chatId.isEmpty() || userId.isEmpty()) {
        return;
    }
    Chat *chat = findChat(chatId);
    if (!chat) {
        return;
    }
    for (ChatMember &member : chat->members) {
        if (member.userId == userId) {
            member.lastReadSeq = qMax(member.lastReadSeq, lastReadSeq);
        }
    }
    if (userId == m_currentUserId) {
        chat->lastReadSeq = qMax(chat->lastReadSeq, lastReadSeq);
        if (lastReadSeq >= latestSeq(chatId)) {
            chat->unreadCount = 0;
        }
    }
    m_cache->saveChat(*chat);
    updateChatList();
    if (chatId == m_currentChatId) {
        renderMessages(false);
    }
}

void ChatPage::recoverFromSnapshotRequired()
{
    m_syncInFlight = false;
    m_snapshotRequired = true;
    m_syncState.lastSeq = m_ws->isOnline() ? m_ws->serverSeq() : 0;
    if (m_syncState.serverEpoch.isEmpty()) {
        m_syncState.serverEpoch = m_ws->serverEpoch();
    }
    saveSyncState();
    requestChats();
    if (!m_currentChatId.isEmpty()) {
        m_api->listMessages(m_currentChatId, QString(), kMessagePageSize);
    }
    showStatus(QStringLiteral(
                   "Сервер требует полную синхронизацию. Кэш истории сохранён, "
                   "список чатов обновляется; догон пропущенных событий "
                   "ограничен."),
               12000);
    updateConnectionUi();
}

QString ChatPage::chatTitle(const Chat &chat) const
{
    QString title = chat.displayTitle(m_currentUserId);
    if (chat.type == QStringLiteral("direct")
        && chat.title.trimmed().isEmpty()) {
        for (const ChatMember &member : chat.members) {
            if (member.userId == m_currentUserId) {
                continue;
            }
            if (member.user.isValid()) {
                return member.user.displayName();
            }
            const auto userIt = m_users.constFind(member.userId);
            if (userIt != m_users.cend()) {
                return userIt->displayName();
            }
        }
        if (!title.isEmpty()) {
            return title;
        }
    }
    return title;
}

QString ChatPage::chatSubtitle(const Chat &chat) const
{
    if (chat.type == QStringLiteral("saved")) {
        return QStringLiteral("Личное хранилище для пересылки");
    }
    if (chat.type == QStringLiteral("direct")) {
        return QStringLiteral("Личный чат");
    }
    return participantsText(chat.members.size());
}

QString ChatPage::chatPreview(const Chat &chat) const
{
    if (const PendingMessage *pending = lastPendingForChat(chat.id)) {
        if (pending->createdAtMs >= chat.lastMessageAtMs) {
            QString text = QStringLiteral("Вы: ")
                + pending->text.simplified();
            if (pending->permanentFailure) {
                text += QStringLiteral(" · не отправлено");
            } else {
                text += QStringLiteral(" · отправка…");
            }
            return text.left(140);
        }
    }
    if (!chat.hasLastMessage) {
        return QStringLiteral("Нет сообщений");
    }

    QString prefix;
    if (!chat.lastMessage.senderId.isEmpty()
        && chat.lastMessage.senderId == m_currentUserId) {
        prefix = QStringLiteral("Вы: ");
    } else if (chat.type == QStringLiteral("group")) {
        prefix = senderName(chat.lastMessage.senderId) + QStringLiteral(": ");
    }
    return prefix + messagePreviewText(chat.lastMessage, 120);
}

QString ChatPage::senderName(const QString &userId) const
{
    if (userId.isEmpty()) {
        return QStringLiteral("Система");
    }
    if (userId == m_currentUserId && !m_currentDisplayName.isEmpty()) {
        return m_currentDisplayName;
    }
    const auto userIt = m_users.constFind(userId);
    if (userIt != m_users.cend()) {
        return userIt->displayName();
    }
    if (const Chat *chat = findChat(m_currentChatId)) {
        for (const ChatMember &member : chat->members) {
            if (member.userId == userId && member.user.isValid()) {
                return member.user.displayName();
            }
        }
    }
    for (const Chat &chat : m_chats) {
        for (const ChatMember &member : chat.members) {
            if (member.userId == userId && member.user.isValid()) {
                return member.user.displayName();
            }
        }
    }
    return QStringLiteral("Пользователь");
}


QString ChatPage::formatListTime(qint64 timestampMs) const
{
    if (timestampMs <= 0) {
        return QString();
    }
    const QDateTime dateTime = QDateTime::fromMSecsSinceEpoch(timestampMs);
    const QDate date = dateTime.date();
    const QDate today = QDate::currentDate();
    if (date == today) {
        return dateTime.toString(QStringLiteral("HH:mm"));
    }
    if (date == today.addDays(-1)) {
        return QStringLiteral("Вчера");
    }
    if (date.year() == today.year()) {
        return dateTime.toString(QStringLiteral("dd.MM"));
    }
    return dateTime.toString(QStringLiteral("dd.MM.yy"));
}

QString ChatPage::formatMessageTime(qint64 timestampMs) const
{
    if (timestampMs <= 0) {
        return QString();
    }
    const QDateTime dateTime = QDateTime::fromMSecsSinceEpoch(timestampMs);
    if (dateTime.date() == QDate::currentDate()) {
        return dateTime.toString(QStringLiteral("HH:mm"));
    }
    return dateTime.toString(QStringLiteral("dd.MM.yyyy HH:mm"));
}

QString ChatPage::messagePreviewText(const Message &message, int maxLength) const
{
    if (message.isDeleted()) {
        return QStringLiteral("Сообщение удалено");
    }
    QString text = message.text.simplified();
    if (message.attachmentCount > 0) {
        if (!text.isEmpty()) {
            text += QLatin1Char(' ');
        }
        text += QStringLiteral("[вложение]");
    }
    if (text.isEmpty()) {
        text = QStringLiteral("Нет текста");
    }
    if (maxLength > 0 && text.size() > maxLength) {
        text = text.left(maxLength - 1) + QStringLiteral("…");
    }
    return text;
}

QString ChatPage::readStateFor(const Chat &chat, const Message &message) const
{
    if (message.senderId != m_currentUserId || message.seq <= 0
        || message.isDeleted()) {
        return QString();
    }
    bool hasOtherMembers = false;
    for (const ChatMember &member : chat.members) {
        if (member.userId == m_currentUserId) {
            continue;
        }
        hasOtherMembers = true;
        if (member.lastReadSeq < message.seq) {
            return QStringLiteral("Отправлено");
        }
    }
    return hasOtherMembers ? QStringLiteral("Прочитано") : QString();
}

QString ChatPage::participantsText(int count) const
{
    if (count <= 0) {
        return QStringLiteral("Нет участников");
    }
    const int mod100 = count % 100;
    const int mod10 = count % 10;
    QString suffix;
    if (mod100 >= 11 && mod100 <= 14) {
        suffix = QStringLiteral("участников");
    } else if (mod10 == 1) {
        suffix = QStringLiteral("участник");
    } else if (mod10 >= 2 && mod10 <= 4) {
        suffix = QStringLiteral("участника");
    } else {
        suffix = QStringLiteral("участников");
    }
    return QStringLiteral("%1 %2").arg(count).arg(suffix);
}


Chat *ChatPage::findChat(const QString &chatId)
{
    for (Chat &chat : m_chats) {
        if (chat.id == chatId) {
            return &chat;
        }
    }
    return nullptr;
}

const Chat *ChatPage::findChat(const QString &chatId) const
{
    for (const Chat &chat : m_chats) {
        if (chat.id == chatId) {
            return &chat;
        }
    }
    return nullptr;
}

int ChatPage::chatIndex(const QString &chatId) const
{
    for (int index = 0; index < m_chats.size(); ++index) {
        if (m_chats.at(index).id == chatId) {
            return index;
        }
    }
    return -1;
}

Chat &ChatPage::ensureChat(const QString &chatId)
{
    const int index = chatIndex(chatId);
    if (index >= 0) {
        return m_chats[index];
    }
    Chat chat;
    chat.id = chatId;
    m_chats.append(chat);
    return m_chats.last();
}

void ChatPage::upsertChat(const Chat &chat, bool mergeLocalState)
{
    if (chat.id.isEmpty()) {
        return;
    }
    const int index = chatIndex(chat.id);
    if (index < 0) {
        m_chats.append(chat);
        return;
    }

    Chat merged = chat;
    const Chat &local = m_chats.at(index);
    if (local.lastMessageAtMs > merged.lastMessageAtMs) {
        merged.lastMessage = local.lastMessage;
        merged.hasLastMessage = local.hasLastMessage;
        merged.lastMessageAtMs = local.lastMessageAtMs;
    }
    if (mergeLocalState) {
        if (merged.members.isEmpty()) {
            merged.members = local.members;
        }
        if (merged.lastReadSeq == 0 && local.lastReadSeq > 0) {
            merged.lastReadSeq = local.lastReadSeq;
            merged.unreadCount = local.unreadCount;
        }
        if (merged.createdAtMs == 0) {
            merged.createdAtMs = local.createdAtMs;
        }
    } else if (local.lastReadSeq > merged.lastReadSeq) {
        merged.lastReadSeq = local.lastReadSeq;
        merged.unreadCount = local.unreadCount;
    }
    m_chats[index] = merged;
}

void ChatPage::removeChat(const QString &chatId)
{
    const int index = chatIndex(chatId);
    if (index < 0) {
        return;
    }
    m_chats.removeAt(index);
    m_messages.remove(chatId);
    m_hasMoreBefore.remove(chatId);
    m_cache->removeChat(chatId);
    if (m_currentChatId == chatId) {
        m_currentChatId.clear();
        m_contentStack->setCurrentWidget(m_emptyPage);
    }
    updateChatList();
}

Message *ChatPage::findMessage(const QString &chatId,
                               const QString &messageId)
{
    auto it = m_messages.find(chatId);
    if (it == m_messages.end()) {
        return nullptr;
    }
    for (Message &message : *it) {
        if (message.id == messageId) {
            return &message;
        }
    }
    return nullptr;
}

const Message *ChatPage::findMessage(const QString &chatId,
                                     const QString &messageId) const
{
    const auto it = m_messages.constFind(chatId);
    if (it == m_messages.cend()) {
        return nullptr;
    }
    for (const Message &message : *it) {
        if (message.id == messageId) {
            return &message;
        }
    }
    return nullptr;
}

void ChatPage::upsertMessage(const Message &message)
{
    if (message.id.isEmpty() || message.chatId.isEmpty()) {
        return;
    }
    QVector<Message> &messages = m_messages[message.chatId];
    for (Message &existing : messages) {
        if (existing.id == message.id) {
            existing = message;
            if (!message.clientMsgId.isEmpty()) {
                removePendingMessage(message.clientMsgId);
            }
            return;
        }
    }
    messages.append(message);
    if (!message.clientMsgId.isEmpty()) {
        removePendingMessage(message.clientMsgId);
    }
}

qint64 ChatPage::latestSeq(const QString &chatId) const
{
    qint64 latest = 0;
    const auto it = m_messages.constFind(chatId);
    if (it != m_messages.cend()) {
        for (const Message &message : *it) {
            latest = qMax(latest, message.seq);
        }
    }
    if (const Chat *chat = findChat(chatId)) {
        if (chat->hasLastMessage) {
            latest = qMax(latest, chat->lastMessage.seq);
        }
    }
    return latest;
}


const PendingMessage *ChatPage::lastPendingForChat(const QString &chatId) const
{
    const PendingMessage *last = nullptr;
    for (const PendingMessage &pending : m_outbox) {
        if (pending.chatId == chatId
            && (!last || pending.createdAtMs >= last->createdAtMs)) {
            last = &pending;
        }
    }
    return last;
}

void ChatPage::showStatus(const QString &message, int timeoutMs)
{
    emit statusMessage(message, timeoutMs);
}
