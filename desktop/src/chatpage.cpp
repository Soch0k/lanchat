#include "chatpage.h"

#include "apiclient.h"
#include "cache.h"
#include "chatutils.h"
#include "rdpcontroller.h"
#include "taskdialog.h"
#include "taskutils.h"

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QColor>
#include <QCryptographicHash>
#include <QCursor>
#include <QDate>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMimeDatabase>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QScrollBar>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStringList>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QShortcut>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>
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
constexpr int kMaxAttachments = 10;
constexpr int kDefaultChunkSize = 4 * 1024 * 1024;

const char *kRetentionNotice =
    "Сервис для пересылки, не для хранения. "
    "Файлы могут быть удалены автоочисткой.";

struct HashResult
{
    bool ok = false;
    QString error;
    QByteArray sha256;
};

HashResult hashFileSha256(const QString &path)
{
    HashResult result;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = file.errorString();
        return result;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        const QByteArray chunk = file.read(1024 * 1024);
        if (chunk.isEmpty() && file.error() != QFileDevice::NoError) {
            result.error = file.errorString();
            return result;
        }
        hash.addData(chunk);
    }
    result.sha256 = hash.result().toHex();
    result.ok = result.sha256.size() == 64;
    if (!result.ok) {
        result.error = QStringLiteral("не удалось вычислить SHA-256");
    }
    return result;
}

QString sanitizeFileName(const QString &name)
{
    QString result = name.trimmed();
    if (result.isEmpty()) {
        return QStringLiteral("file");
    }
    for (QChar &character : result) {
        if (character.unicode() < 0x20
            || QStringLiteral("/\\:*?\"<>|").contains(character)) {
            character = QLatin1Char('_');
        }
    }
    result = result.trimmed();
    if (result.isEmpty() || result == QStringLiteral(".")) {
        return QStringLiteral("file");
    }
    return result;
}

QString uniqueDownloadPath(const QString &directory, const QString &fileName)
{
    const QDir dir(directory);
    const QFileInfo info(fileName);
    const QString base = info.completeBaseName().isEmpty()
        ? sanitizeFileName(fileName)
        : info.completeBaseName();
    const QString suffix = info.suffix();
    QString candidate = dir.filePath(fileName);
    int counter = 1;
    while (QFileInfo::exists(candidate)) {
        const QString numbered = suffix.isEmpty()
            ? QStringLiteral("%1 (%2)").arg(base).arg(counter)
            : QStringLiteral("%1 (%2).%3").arg(base).arg(counter).arg(suffix);
        candidate = dir.filePath(numbered);
        ++counter;
    }
    return candidate;
}

QIcon attachmentIcon(const Attachment &attachment)
{
    QString themeName;
    if (attachment.isImage()) {
        themeName = QStringLiteral("image-x-generic");
    } else if (attachment.kind == QStringLiteral("video")) {
        themeName = QStringLiteral("video-x-generic");
    } else if (attachment.kind == QStringLiteral("audio")) {
        themeName = QStringLiteral("audio-x-generic");
    } else if (attachment.kind == QStringLiteral("archive")) {
        themeName = QStringLiteral("package-x-generic");
    } else if (attachment.kind == QStringLiteral("document")) {
        themeName = QStringLiteral("x-office-document");
    } else {
        themeName = QStringLiteral("text-x-generic");
    }
    QIcon icon = QIcon::fromTheme(themeName);
    if (icon.isNull()) {
        icon = QApplication::style()->standardIcon(QStyle::SP_FileIcon);
    }
    return icon;
}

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
    NewChatDialog(const QVector<UserSummary> &personalUsers,
                  const QVector<UserSummary> &groupUsers,
                  const QString &currentUserId, QWidget *parent = nullptr)
        : QDialog(parent)
        , m_personalUsers(personalUsers)
        , m_groupUsers(groupUsers)
        , m_currentUserId(currentUserId)
    {
        setWindowTitle(QStringLiteral("Новый чат"));
        setModal(true);
        resize(620, 620);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 18, 18, 18);
        layout->setSpacing(10);

        auto *title = new QLabel(QStringLiteral("Новый чат"), this);
        title->setStyleSheet(QStringLiteral("font-size: 17px; font-weight: 600;"));
        layout->addWidget(title);

        m_tabs = new QTabWidget(this);
        m_tabs->setObjectName(QStringLiteral("newChatTabs"));
        layout->addWidget(m_tabs, 1);

        auto *personalPage = new QWidget(m_tabs);
        auto *personalLayout = new QVBoxLayout(personalPage);
        personalLayout->setContentsMargins(8, 10, 8, 8);
        personalLayout->setSpacing(8);
        auto *personalHint = new QLabel(
            QStringLiteral("Выберите сотрудника для нового личного чата. "
                           "Существующий чат открывается в списке слева."),
            personalPage);
        personalHint->setWordWrap(true);
        personalHint->setStyleSheet(QStringLiteral("color: palette(text);"));
        personalLayout->addWidget(personalHint);
        m_personalSearch = new QLineEdit(personalPage);
        m_personalSearch->setPlaceholderText(
            QStringLiteral("Поиск по имени, логину или должности"));
        m_personalSearch->setClearButtonEnabled(true);
        personalLayout->addWidget(m_personalSearch);
        m_personalList = new QListWidget(personalPage);
        m_personalList->setAlternatingRowColors(true);
        m_personalList->setSelectionMode(QAbstractItemView::SingleSelection);
        m_personalList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        personalLayout->addWidget(m_personalList, 1);
        m_tabs->addTab(personalPage, QStringLiteral("Личный чат"));

        auto *groupPage = new QWidget(m_tabs);
        auto *groupLayout = new QVBoxLayout(groupPage);
        groupLayout->setContentsMargins(8, 10, 8, 8);
        groupLayout->setSpacing(8);
        m_groupTitle = new QLineEdit(groupPage);
        m_groupTitle->setObjectName(QStringLiteral("newGroupTitle"));
        m_groupTitle->setPlaceholderText(QStringLiteral("Название группы *"));
        m_groupTitle->setMaxLength(100);
        groupLayout->addWidget(m_groupTitle);
        auto *groupHint = new QLabel(
            QStringLiteral("Отметьте одного или нескольких сотрудников. "
                           "Они сразу попадут в групповой чат."),
            groupPage);
        groupHint->setWordWrap(true);
        groupHint->setStyleSheet(QStringLiteral("color: palette(text);"));
        groupLayout->addWidget(groupHint);
        m_groupSearch = new QLineEdit(groupPage);
        m_groupSearch->setPlaceholderText(
            QStringLiteral("Поиск по имени, логину или должности"));
        m_groupSearch->setClearButtonEnabled(true);
        groupLayout->addWidget(m_groupSearch);
        m_groupList = new QListWidget(groupPage);
        m_groupList->setAlternatingRowColors(true);
        m_groupList->setSelectionMode(QAbstractItemView::SingleSelection);
        m_groupList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        groupLayout->addWidget(m_groupList, 1);
        m_tabs->addTab(groupPage, QStringLiteral("Создать группу"));

        auto *buttons = new QHBoxLayout;
        buttons->addStretch(1);
        auto *cancelButton = new QPushButton(QStringLiteral("Отмена"), this);
        m_createButton = new QPushButton(QStringLiteral("Создать чат"), this);
        m_createButton->setDefault(true);
        buttons->addWidget(cancelButton);
        buttons->addWidget(m_createButton);
        layout->addLayout(buttons);

        connect(m_personalSearch, &QLineEdit::textChanged, this,
                [this]() { rebuildPersonal(); });
        connect(m_groupSearch, &QLineEdit::textChanged, this,
                [this]() { rebuildGroup(); });
        connect(m_groupTitle, &QLineEdit::textChanged, this,
                [this]() { updateCreateButton(); });
        connect(m_tabs, &QTabWidget::currentChanged, this,
                [this](int) { updateCreateButton(); });
        connect(m_personalList, &QListWidget::currentRowChanged, this,
                [this](int) { updateCreateButton(); });
        connect(m_groupList, &QListWidget::itemChanged, this,
                [this](QListWidgetItem *item) {
                    if (!item || (item->flags() & Qt::ItemIsUserCheckable) == 0) {
                        return;
                    }
                    if (item->checkState() == Qt::Checked) {
                        m_groupChecked.insert(item->data(Qt::UserRole).toString());
                    } else {
                        m_groupChecked.remove(item->data(Qt::UserRole).toString());
                    }
                    updateCreateButton();
                });
        connect(m_personalList, &QListWidget::itemDoubleClicked, this,
                [this](QListWidgetItem *item) {
                    if (item && (item->flags() & Qt::ItemIsEnabled)) {
                        accept();
                    }
                });
        connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
        connect(m_createButton, &QPushButton::clicked, this, [this]() {
            if (isGroupMode()) {
                if (groupTitle().isEmpty()) {
                    QMessageBox::information(
                        this, QStringLiteral("Новая группа"),
                        QStringLiteral("Введите название группы."));
                    m_groupTitle->setFocus();
                    return;
                }
                if (selectedGroupMemberIds().isEmpty()) {
                    QMessageBox::information(
                        this, QStringLiteral("Новая группа"),
                        QStringLiteral("Отметьте хотя бы одного сотрудника."));
                    return;
                }
                accept();
                return;
            }
            if (!selectedUserId().isEmpty()) {
                accept();
            }
        });

        rebuildPersonal();
        rebuildGroup();
        updateCreateButton();
    }

    bool isGroupMode() const
    {
        return m_tabs && m_tabs->currentIndex() == 1;
    }

    QString selectedUserId() const
    {
        if (isGroupMode()) {
            return QString();
        }
        const QListWidgetItem *item = m_personalList->currentItem();
        if (!item || (item->flags() & Qt::ItemIsEnabled) == 0) {
            return QString();
        }
        return item->data(Qt::UserRole).toString();
    }

    QStringList selectedGroupMemberIds() const
    {
        QStringList result;
        for (int row = 0; row < m_groupList->count(); ++row) {
            const QListWidgetItem *item = m_groupList->item(row);
            if (item && item->checkState() == Qt::Checked) {
                const QString id = item->data(Qt::UserRole).toString();
                if (!id.isEmpty() && !result.contains(id)) {
                    result.append(id);
                }
            }
        }
        return result;
    }

    QString groupTitle() const
    {
        return m_groupTitle ? m_groupTitle->text().trimmed() : QString();
    }

private:
    void rebuildPersonal()
    {
        const QString query = m_personalSearch->text().trimmed().toLower();
        m_personalList->clear();
        for (const UserSummary &user : m_personalUsers) {
            if (user.id == m_currentUserId || !matches(user, query)) {
                continue;
            }
            auto *item = new QListWidgetItem(userLabel(user), m_personalList);
            item->setData(Qt::UserRole, user.id);
            if (!user.position.isEmpty()) {
                item->setToolTip(user.position);
            }
        }
        if (m_personalList->count() > 0) {
            m_personalList->setCurrentRow(0);
        } else {
            auto *empty = new QListWidgetItem(
                QStringLiteral("Нет доступных сотрудников для личного чата"),
                m_personalList);
            empty->setFlags(Qt::NoItemFlags);
        }
        updateCreateButton();
    }

    void rebuildGroup()
    {
        const QString query = m_groupSearch->text().trimmed().toLower();
        {
            const QSignalBlocker blocker(m_groupList);
            m_groupList->clear();
            for (const UserSummary &user : m_groupUsers) {
                if (user.id == m_currentUserId || !matches(user, query)) {
                    continue;
                }
                auto *item = new QListWidgetItem(userLabel(user), m_groupList);
                item->setData(Qt::UserRole, user.id);
                item->setFlags(item->flags()
                               | Qt::ItemIsUserCheckable
                               | Qt::ItemIsEnabled
                               | Qt::ItemIsSelectable);
                item->setCheckState(m_groupChecked.contains(user.id)
                                        ? Qt::Checked
                                        : Qt::Unchecked);
                if (!user.position.isEmpty()) {
                    item->setToolTip(user.position);
                }
            }
            if (m_groupList->count() == 0) {
                auto *empty = new QListWidgetItem(
                    QStringLiteral("Сотрудники не найдены"), m_groupList);
                empty->setFlags(Qt::NoItemFlags);
            }
        }
        updateCreateButton();
    }

    static bool matches(const UserSummary &user, const QString &query)
    {
        if (query.isEmpty()) {
            return true;
        }
        const QString haystack = (user.fullName + QLatin1Char(' ')
                                  + user.username + QLatin1Char(' ')
                                  + user.position)
                                     .toLower();
        return haystack.contains(query);
    }

    static QString userLabel(const UserSummary &user)
    {
        QString text = user.displayName();
        if (!user.username.isEmpty()) {
            text += QStringLiteral(" | ") + user.username;
        }
        if (!user.position.isEmpty()) {
            text += QStringLiteral(" · ") + user.position;
        }
        return text;
    }

    void updateCreateButton()
    {
        if (!m_createButton) {
            return;
        }
        if (isGroupMode()) {
            m_createButton->setText(QStringLiteral("Создать группу"));
            m_createButton->setEnabled(!groupTitle().isEmpty()
                                       && !selectedGroupMemberIds().isEmpty());
        } else {
            m_createButton->setText(QStringLiteral("Создать чат"));
            m_createButton->setEnabled(!selectedUserId().isEmpty());
        }
    }

    QVector<UserSummary> m_personalUsers;
    QVector<UserSummary> m_groupUsers;
    QString m_currentUserId;
    QTabWidget *m_tabs = nullptr;
    QLineEdit *m_personalSearch = nullptr;
    QListWidget *m_personalList = nullptr;
    QLineEdit *m_groupTitle = nullptr;
    QLineEdit *m_groupSearch = nullptr;
    QListWidget *m_groupList = nullptr;
    QSet<QString> m_groupChecked;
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

    auto *findShortcut = new QShortcut(QKeySequence::Find, this);
    findShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(findShortcut, &QShortcut::activated, this,
            &ChatPage::showChatSearch);
    auto *newChatShortcut =
        new QShortcut(QKeySequence(QStringLiteral("Ctrl+N")), this);
    newChatShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(newChatShortcut, &QShortcut::activated, this,
            &ChatPage::createNewChat);

    m_retryTimer = new QTimer(this);
    m_retryTimer->setInterval(2000);
    connect(m_retryTimer, &QTimer::timeout, this, &ChatPage::processOutbox);

    m_readTimer = new QTimer(this);
    m_readTimer->setSingleShot(true);
    m_readTimer->setInterval(400);
    connect(m_readTimer, &QTimer::timeout, this, &ChatPage::flushMarkRead);

    m_taskNoticeTimer = new QTimer(this);
    m_taskNoticeTimer->setSingleShot(true);
    m_taskNoticeTimer->setInterval(9000);
    connect(m_taskNoticeTimer, &QTimer::timeout, this, [this]() {
        if (m_taskNoticeRow) {
            m_taskNoticeRow->hide();
        }
    });

    m_taskBadgeTimer = new QTimer(this);
    m_taskBadgeTimer->setSingleShot(true);
    m_taskBadgeTimer->setInterval(400);
    connect(m_taskBadgeTimer, &QTimer::timeout, this,
            &ChatPage::updateTaskBadge);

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

    connect(m_api, &ApiClient::uploadStarted, this,
            &ChatPage::handleUploadStarted);
    connect(m_api, &ApiClient::uploadChunkAccepted, this,
            &ChatPage::handleUploadChunkAccepted);
    connect(m_api, &ApiClient::uploadCompleted, this,
            &ChatPage::handleUploadCompleted);
    connect(m_api, &ApiClient::uploadFailed, this, &ChatPage::handleUploadFailed);
    connect(m_api, &ApiClient::uploadCanceled, this,
            &ChatPage::handleUploadCanceled);
    connect(m_api, &ApiClient::downloadProgress, this,
            &ChatPage::handleDownloadProgress);
    connect(m_api, &ApiClient::downloadFinished, this,
            &ChatPage::handleDownloadFinished);
    connect(m_api, &ApiClient::downloadFailed, this,
            &ChatPage::handleDownloadFailed);
    connect(m_api, &ApiClient::downloadCanceled, this,
            &ChatPage::handleDownloadCanceled);
    connect(m_api, &ApiClient::thumbnailFetched, this,
            &ChatPage::handleThumbnailFetched);
    connect(m_api, &ApiClient::thumbnailFailed, this,
            &ChatPage::handleThumbnailFailed);
    connect(m_api, &ApiClient::savedItemsReceived, this,
            &ChatPage::handleSavedItemsReceived);
    connect(m_api, &ApiClient::messageSaved, this,
            &ChatPage::handleMessageSaved);
    connect(m_api, &ApiClient::fileSaved, this, &ChatPage::handleFileSaved);
    connect(m_api, &ApiClient::savedRemoved, this,
            &ChatPage::handleSavedRemoved);

    connect(m_api, &ApiClient::tasksReceived, this,
            &ChatPage::handleTasksReceived);
    connect(m_api, &ApiClient::taskCreated, this, &ChatPage::handleTaskCreated);
    connect(m_api, &ApiClient::taskUpdated, this, &ChatPage::handleTaskUpdated);
    connect(m_api, &ApiClient::taskStatusChanged, this,
            &ChatPage::handleTaskUpdated);
    connect(m_api, &ApiClient::taskCancelled, this,
            &ChatPage::handleTaskUpdated);
    connect(m_api, &ApiClient::taskReopened, this,
            &ChatPage::handleTaskUpdated);
    connect(m_api, &ApiClient::supportInfoReceived, this,
            &ChatPage::handleSupportInfoReceived);
    connect(m_api, &ApiClient::rdpAuditRecorded, this,
            &ChatPage::handleRdpAuditRecorded);

    connect(m_ws, &WsClient::stateChanged, this, &ChatPage::handleWsStateChanged);
    connect(m_ws, &WsClient::helloReceived, this, &ChatPage::handleWsHello);
    connect(m_ws, &WsClient::eventReceived, this, &ChatPage::handleWsEvent);
    connect(m_ws, &WsClient::tokenExpired, this, [this]() {
        if (!m_active || m_logoutRequested) {
            return;
        }
        // 4401 не означает конец сессии: refresh-токен ещё может быть валиден.
        showStatus(QStringLiteral("Access-токен истёк. Обновление сессии…"), 4000);
        m_api->refreshSession();
    });
    connect(m_ws, &WsClient::sessionRevoked, this, [this]() {
        handleWsAuthFailure(
            QStringLiteral("Сессия отозвана администратором. Войдите снова."),
            true);
    });
    connect(m_api, &ApiClient::sessionRefreshed, this, [this]() {
        if (!m_active) {
            return;
        }
        // Обновляем токен для переподключения. Уже открытый WS не трогаем:
        // его соединение не зависит от истечения access-токена.
        m_ws->setAccessToken(m_api->accessToken());
        if (m_ws->state() != WsClient::State::Online) {
            m_ws->setServerUrl(m_api->serverUrl());
            m_ws->open(m_api->accessToken());
        }
        showStatus(QStringLiteral("Сессия обновлена."), 3000);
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
    setAcceptDrops(true);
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
        "QLabel#chatTitle { font-size: 18px; font-weight: 600; }"
        "QLabel#chatSubtitle { color: palette(text); font-size: 11px; }"
        "QLabel#connectionLabel { font-size: 11px; }"
        "QFrame#chatHeader { border-bottom: 1px solid palette(mid); }"
        "QFrame#composerFrame { border-top: 1px solid palette(mid); }"
        "QFrame#taskCard { background: palette(alternate-base);"
        " border: 1px solid palette(mid); border-radius: 8px; }"
        "QLabel#taskNotice { background: #FFF4D6; color: #5A4300;"
        " border: 1px solid #E3C46A; border-radius: 6px; padding: 7px 10px; }"
        "QLabel#taskOverdueBadge { color: white; background: #B3261E;"
        " border-radius: 4px; padding: 2px 7px; font-weight: 600; }"
        "QFrame#replyBanner { background: palette(alternate-base);"
        " border: 1px solid palette(mid); border-radius: 6px; }"
        "QLabel#savedNotice { background: #FFF4D6; color: #5A4300;"
        " border: 1px solid #E3C46A; border-radius: 6px; padding: 7px 10px; }"
        "QFrame#attachmentCard { background: palette(alternate-base);"
        " border: 1px solid palette(mid); border-radius: 8px; }"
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
    auto *heading = new QPushButton(QStringLiteral("Чаты"), sidebar);
    heading->setObjectName(QStringLiteral("chatsHeading"));
    heading->setFlat(true);
    heading->setCursor(Qt::PointingHandCursor);
    heading->setToolTip(QStringLiteral("Открыть поиск по чатам"));
    heading->setStyleSheet(
        QStringLiteral("QPushButton#chatsHeading { font-size: 18px; "
                       "font-weight: 600; text-align: left; padding: 0; }"));
    header->addWidget(heading);
    header->addStretch(1);

    m_savedButton = new QPushButton(QStringLiteral("Избранное"), sidebar);
    m_savedButton->setToolTip(
        QStringLiteral("Открыть личный чат «Избранное» (пересылка, не архив)"));
    header->addWidget(m_savedButton);

    m_newChatButton = new QPushButton(QStringLiteral("Новый чат"), sidebar);
    m_newChatButton->setToolTip(QStringLiteral("Создать личный чат с сотрудником"));
    header->addWidget(m_newChatButton);
    layout->addLayout(header);

    m_chatSearchEdit = new QLineEdit(sidebar);
    m_chatSearchEdit->setObjectName(QStringLiteral("chatSearchEdit"));
    m_chatSearchEdit->setPlaceholderText(
        QStringLiteral("Поиск по названию или последнему сообщению"));
    m_chatSearchEdit->setClearButtonEnabled(true);
    m_chatSearchEdit->installEventFilter(this);
    layout->addWidget(m_chatSearchEdit);
    m_chatSearchEdit->hide();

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
        QStringLiteral("color: palette(text); padding: 16px;"));
    m_emptyChatsLabel->hide();
    layout->addWidget(m_emptyChatsLabel, 1);

    connect(m_newChatButton, &QPushButton::clicked, this,
            &ChatPage::createNewChat);
    connect(m_savedButton, &QPushButton::clicked, this,
            &ChatPage::openSavedChat);
    connect(heading, &QPushButton::clicked, this, &ChatPage::toggleChatSearch);
    connect(m_chatSearchEdit, &QLineEdit::textChanged, this, [this]() {
        updateChatList();
    });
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

                QAction *createTaskAction = nullptr;
                QAction *rdpAction = nullptr;
                const QString peerId = directPeerId(*chat);
                const QString peerName = peerId.isEmpty()
                    ? QString()
                    : userDisplayName(peerId);
                if (chat->type == QStringLiteral("direct")
                    && !peerId.isEmpty()) {
                    if (canCreateTasks()) {
                        menu.addSeparator();
                        createTaskAction = menu.addAction(
                            QStringLiteral("Создать задание"));
                    }
                    if (isAdmin()) {
                        if (!createTaskAction) {
                            menu.addSeparator();
                        }
                        rdpAction = menu.addAction(
                            QStringLiteral("Подключиться RDP"));
                    }
                }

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
                } else if (createTaskAction && chosen == createTaskAction) {
                    selectChat(chatId);
                    startTaskCreationForUser(peerId, peerName);
                } else if (rdpAction && chosen == rdpAction) {
                    requestRdp(peerId, peerName);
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
    m_chatTitle->setTextFormat(Qt::PlainText);
    m_chatTitle->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_chatSubtitle = new QLabel(headerFrame);
    m_chatSubtitle->setObjectName(QStringLiteral("chatSubtitle"));
    m_chatSubtitle->setTextFormat(Qt::PlainText);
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

    m_membersButton = new QPushButton(QStringLiteral("Участники"), headerFrame);
    m_membersButton->setToolTip(
        QStringLiteral("Профиль участника: задание и RDP для администратора"));
    m_membersButton->setEnabled(false);
    headerLayout->addWidget(m_membersButton);
    connect(m_membersButton, &QPushButton::clicked, this,
            &ChatPage::showMembersMenu);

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

    m_savedNotice = new QLabel(QString::fromUtf8(kRetentionNotice), page);
    m_savedNotice->setObjectName(QStringLiteral("savedNotice"));
    m_savedNotice->setWordWrap(true);
    m_savedNotice->setTextFormat(Qt::PlainText);
    QFont noticeFont = m_savedNotice->font();
    noticeFont.setBold(true);
    m_savedNotice->setFont(noticeFont);
    m_savedNotice->setContentsMargins(0, 0, 0, 0);
    auto *noticeRow = new QWidget(page);
    auto *noticeLayout = new QVBoxLayout(noticeRow);
    noticeLayout->setContentsMargins(14, 8, 14, 0);
    noticeLayout->addWidget(m_savedNotice);
    m_savedNoticeRow = noticeRow;
    m_savedNoticeRow->hide();
    layout->addWidget(m_savedNoticeRow);

    m_taskNoticeRow = new QWidget(page);
    auto *taskNoticeLayout = new QVBoxLayout(m_taskNoticeRow);
    taskNoticeLayout->setContentsMargins(14, 8, 14, 0);
    m_taskNoticeLabel = new QLabel(m_taskNoticeRow);
    m_taskNoticeLabel->setObjectName(QStringLiteral("taskNotice"));
    m_taskNoticeLabel->setWordWrap(true);
    m_taskNoticeLabel->setTextFormat(Qt::PlainText);
    m_taskNoticeLabel->setContentsMargins(0, 0, 0, 0);
    taskNoticeLayout->addWidget(m_taskNoticeLabel);
    m_taskNoticeRow->hide();
    layout->addWidget(m_taskNoticeRow);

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

    m_attachmentBar = new QWidget(composerFrame);
    m_attachmentLayout = new QVBoxLayout(m_attachmentBar);
    m_attachmentLayout->setContentsMargins(0, 0, 0, 0);
    m_attachmentLayout->setSpacing(5);
    m_attachmentBar->hide();
    composerOuter->addWidget(m_attachmentBar);

    auto *composerRow = new QHBoxLayout;
    composerRow->setSpacing(8);
    m_attachButton = new QPushButton(QStringLiteral("Прикрепить"), composerFrame);
    m_attachButton->setToolTip(
        QStringLiteral("Прикрепить файлы (до %1). Можно перетащить файлы в чат.")
            .arg(kMaxAttachments));
    m_attachButton->setMinimumWidth(108);
    composerRow->addWidget(m_attachButton, 0, Qt::AlignBottom);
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
    connect(m_attachButton, &QPushButton::clicked, this, &ChatPage::pickFiles);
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
    text->setStyleSheet(QStringLiteral("color: palette(text);"));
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
    if (watched == m_chatSearchEdit && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Escape) {
            hideChatSearch();
            return true;
        }
    }
    if (watched == m_composer && event->type() == QEvent::DragEnter) {
        dragEnterEvent(static_cast<QDragEnterEvent *>(event));
        return true;
    }
    if (watched == m_composer && event->type() == QEvent::Drop) {
        dropEvent(static_cast<QDropEvent *>(event));
        return true;
    }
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

void ChatPage::dragEnterEvent(QDragEnterEvent *event)
{
    if (!m_active || m_currentChatId.isEmpty() || !event->mimeData()->hasUrls()) {
        event->ignore();
        return;
    }
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile()) {
            event->acceptProposedAction();
            return;
        }
    }
    event->ignore();
}

void ChatPage::dropEvent(QDropEvent *event)
{
    if (!m_active || m_currentChatId.isEmpty()) {
        return;
    }
    QStringList paths;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile()) {
            paths.append(url.toLocalFile());
        }
    }
    if (paths.isEmpty()) {
        return;
    }
    event->acceptProposedAction();
    attachFiles(paths);
}

bool ChatPage::isActive() const
{
    return m_active;
}

QString ChatPage::currentChatId() const
{
    return m_currentChatId;
}

void ChatPage::openChatById(const QString &chatId)
{
    if (!m_active || chatId.isEmpty()) {
        return;
    }
    if (findChat(chatId)) {
        selectChat(chatId);
        return;
    }
    requestChats();
    showStatus(QStringLiteral("Открытие чата…"), 3000);
}

void ChatPage::updateCurrentUser(const QJsonObject &user)
{
    const QString id = user.value(QStringLiteral("id")).toString();
    if (!id.isEmpty()) {
        m_currentUserId = id;
    }
    const QString fullName =
        user.value(QStringLiteral("full_name")).toString().trimmed();
    if (!fullName.isEmpty()) {
        m_currentDisplayName = fullName;
    }
    const QString role = user.value(QStringLiteral("role")).toString();
    if (!role.isEmpty()) {
        m_currentRole = role;
    }
    updateChatHeader();
    if (!m_currentChatId.isEmpty()) {
        renderMessages(false);
    }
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
    m_newChatDialogPending = false;
    m_usersRequested = false;
    m_currentChatId.clear();
    m_replyToId.clear();
    m_replyChatId.clear();
    m_replySender.clear();
    m_replyText.clear();
    m_uploads.clear();
    m_thumbnails.clear();
    m_thumbnailRequests.clear();
    m_downloadPercents.clear();
    m_savedIdByMessage.clear();
    m_savedIdByAttachment.clear();
    m_retentionNotice.clear();
    m_savedItemsRequested = false;
    m_openSavedAfterChats = false;
    m_tasks.clear();
    m_rdpIntents.clear();
    m_taskNotifySeen.clear();
    m_lastTaskNotifyMs.clear();
    m_pendingTaskAssigneeId.clear();
    m_pendingTaskAssigneeName.clear();
    if (m_taskNoticeRow) {
        m_taskNoticeRow->hide();
    }

    const UserSummary me = UserSummary::fromJson(user);
    m_currentUserId = me.id;
    if (m_currentUserId.isEmpty()) {
        m_currentUserId = user.value(QStringLiteral("user_id")).toString();
    }
    m_currentDisplayName = me.id.isEmpty() ? QString()
                                           : me.displayName();
    m_currentRole = me.role;
    if (m_currentRole.isEmpty()) {
        m_currentRole = user.value(QStringLiteral("role")).toString();
    }

    if (m_cache->isOpen()) {
        m_chats = m_cache->loadChats();
        m_users.clear();
        const QVector<UserSummary> cachedUsers = m_cache->loadUsers();
        for (const UserSummary &cachedUser : cachedUsers) {
            m_users.insert(cachedUser.id, cachedUser);
        }
        m_syncState = m_cache->loadSyncState();
        mergeSavedItems(m_cache->loadSavedItems());
    } else {
        showStatus(QStringLiteral(
                       "Локальный кэш недоступен: история не сохраняется."),
                   9000);
    }

    updateAttachmentBar();
    updateSavedNotice();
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
    m_api->listTasks(QStringLiteral("assignee"), QString(), QString(), false,
                     QString(), 100);
}

void ChatPage::stop()
{
    m_active = false;
    m_logoutRequested = false;
    m_syncInFlight = false;
    m_snapshotRequired = false;
    m_newChatDialogPending = false;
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
    m_currentRole.clear();
    m_currentChatId.clear();
    m_tasks.clear();
    m_rdpIntents.clear();
    m_taskNotifySeen.clear();
    m_lastTaskNotifyMs.clear();
    m_pendingTaskAssigneeId.clear();
    m_pendingTaskAssigneeName.clear();
    if (m_taskNoticeTimer) {
        m_taskNoticeTimer->stop();
    }
    if (m_taskNoticeRow) {
        m_taskNoticeRow->hide();
    }
    if (m_taskBadgeTimer) {
        m_taskBadgeTimer->stop();
    }
    m_taskBadgeCount = 0;
    emit taskBadgeChanged(0);
    m_replyToId.clear();
    m_replyChatId.clear();
    m_replySender.clear();
    m_replyText.clear();
    for (const UploadTask &task : m_uploads) {
        if (!task.uploadId.isEmpty()) {
            m_api->cancelUpload(task.localId, task.uploadId);
        }
    }
    m_uploads.clear();
    m_thumbnails.clear();
    m_thumbnailRequests.clear();
    m_downloadPercents.clear();
    m_savedIdByMessage.clear();
    m_savedIdByAttachment.clear();
    m_savedItemsRequested = false;
    m_openSavedAfterChats = false;

    if (m_attachmentLayout) {
        while (QLayoutItem *item = m_attachmentLayout->takeAt(0)) {
            if (QWidget *widget = item->widget()) {
                widget->deleteLater();
            }
            delete item;
        }
    }
    if (m_attachmentBar) {
        m_attachmentBar->hide();
    }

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
    m_api->listTasks(QStringLiteral("assignee"), QString(), QString(), false,
                     QString(), 100);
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
        m_api->getUsers(QString(), 500);
    }
}

void ChatPage::createNewChat()
{
    if (!m_active) {
        return;
    }
    if (m_newChatDialogPending) {
        showStatus(QStringLiteral("Справочник сотрудников уже загружается…"),
                   3000);
        return;
    }

    // Не полагаемся на кэш: /users запрашивается при каждом открытии формы,
    // чтобы новый сотрудник появился без перезапуска клиента.
    m_newChatDialogPending = true;
    showStatus(QStringLiteral("Загрузка справочника сотрудников…"), 4000);
    m_api->getUsers(QString(), 500);
}

void ChatPage::openNewChatDialog()
{
    QVector<UserSummary> userList;
    userList.reserve(m_users.size());
    for (auto it = m_users.cbegin(); it != m_users.cend(); ++it) {
        userList.append(it.value());
    }
    openNewChatDialog(userList);
}

void ChatPage::openNewChatDialog(const QVector<UserSummary> &sourceUsers)
{
    const QVector<UserSummary> personal = ChatFilters::newChatCandidates(
        sourceUsers, m_chats, m_currentUserId);
    QVector<UserSummary> groupUsers;
    for (const UserSummary &user : sourceUsers) {
        if (user.isValid() && user.id != m_currentUserId
            && user.status != QStringLiteral("disabled")) {
            groupUsers.append(user);
        }
    }
    if (personal.isEmpty() && groupUsers.isEmpty()) {
        QMessageBox::information(
            this, QStringLiteral("Новый чат"),
            QStringLiteral("Нет активных сотрудников. Сначала добавьте "
                           "сотрудников в админ-панели."));
        return;
    }

    NewChatDialog dialog(personal, groupUsers, m_currentUserId, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    if (dialog.isGroupMode()) {
        const QString title = dialog.groupTitle();
        const QStringList members = dialog.selectedGroupMemberIds();
        if (title.isEmpty() || members.isEmpty()) {
            return;
        }
        showStatus(QStringLiteral("Создание группы…"), 4000);
        m_api->createGroupChat(title, members);
        return;
    }
    const QString userId = dialog.selectedUserId();
    if (userId.isEmpty()) {
        return;
    }
    showStatus(QStringLiteral("Создание личного чата…"), 4000);
    m_api->createDirectChat(userId);
}

void ChatPage::openSavedChat()
{
    if (!m_active) {
        return;
    }
    for (const Chat &chat : m_chats) {
        if (chat.type == QStringLiteral("saved")) {
            selectChat(chat.id);
            return;
        }
    }

    m_openSavedAfterChats = true;
    requestChats();
    showStatus(QStringLiteral("Открытие «Избранного»…"), 4000);
}

void ChatPage::toggleChatSearch()
{
    if (m_chatSearchEdit && !m_chatSearchEdit->isHidden()) {
        hideChatSearch();
    } else {
        showChatSearch();
    }
}

void ChatPage::showChatSearch()
{
    if (!m_chatSearchEdit) {
        return;
    }
    if (!m_active) {
        return;
    }
    m_chatSearchEdit->show();
    m_chatSearchEdit->setFocus();
    m_chatSearchEdit->selectAll();
    updateChatList();
}

void ChatPage::hideChatSearch()
{
    if (!m_chatSearchEdit) {
        return;
    }
    m_chatSearchEdit->clear();
    m_chatSearchEdit->hide();
    updateChatList();
}

bool ChatPage::chatMatchesFilter(const Chat &chat) const
{
    if (!m_chatSearchEdit) {
        return true;
    }
    return ChatFilters::chatMatchesSearch(
        chatTitle(chat), chatPreview(chat), m_chatSearchEdit->text());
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
    const QString query = m_chatSearchEdit
        ? m_chatSearchEdit->text().trimmed()
        : QString();
    QVector<const Chat *> visibleChats;
    visibleChats.reserve(m_chats.size());
    for (const Chat &chat : m_chats) {
        if (chatMatchesFilter(chat)) {
            visibleChats.append(&chat);
        }
    }

    QScrollBar *listScrollBar = m_chatList->verticalScrollBar();
    const int listScrollValue = listScrollBar ? listScrollBar->value() : 0;
    {
        const QSignalBlocker blocker(m_chatList);
        m_chatList->clear();
        for (const Chat *chatPtr : visibleChats) {
            const Chat &chat = *chatPtr;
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

    const bool allChatsEmpty = m_chats.isEmpty();
    const bool visibleEmpty = visibleChats.isEmpty();
    m_chatList->setVisible(!visibleEmpty);
    m_emptyChatsLabel->setVisible(visibleEmpty);
    if (visibleEmpty) {
        m_emptyChatsLabel->setText(
            allChatsEmpty
                ? QStringLiteral("Пока нет чатов.\n\nНажмите «Новый чат», "
                                 "чтобы начать переписку с сотрудником.")
                : (query.isEmpty()
                       ? QStringLiteral("Пока нет чатов.")
                       : QStringLiteral("Ничего не найдено.\n\nИзмените запрос "
                                        "или очистите поиск (Esc).")));
    }
    if (allChatsEmpty && !m_currentChatId.isEmpty()) {
        m_currentChatId.clear();
        m_contentStack->setCurrentWidget(m_emptyPage);
        updateChatHeader();
    }

    if (!visibleEmpty) {
        int row = -1;
        for (int index = 0; index < m_chatList->count(); ++index) {
            if (m_chatList->item(index)->data(ChatIdRole).toString()
                == selectedId) {
                row = index;
                break;
            }
        }

        if (row >= 0) {
            const QSignalBlocker blocker(m_chatList);
            m_chatList->setCurrentRow(row);
        }
        // Если текущий чат не попал в фильтр, разговор не закрываем:
        // поиск лишь сужает список слева.
        if (listScrollBar) {
            listScrollBar->setValue(qMin(listScrollValue,
                                         listScrollBar->maximum()));
        }
    }

    if (m_openSavedAfterChats) {
        for (const Chat &chat : m_chats) {
            if (chat.type == QStringLiteral("saved")) {
                m_openSavedAfterChats = false;
                selectChat(chat.id);
                break;
            }
        }
    }

    if (!visibleChats.isEmpty() && m_currentChatId.isEmpty()) {
        selectChat(visibleChats.first()->id);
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
        if (m_membersButton) {
            m_membersButton->setEnabled(false);
            m_membersButton->hide();
        }
        return;
    }

    m_chatTitle->setText(chatTitle(*chat));
    m_chatSubtitle->setText(chatSubtitle(*chat));
    m_pinButton->setEnabled(true);
    m_pinButton->setText(chat->pinned ? QStringLiteral("Открепить")
                                      : QStringLiteral("Закрепить"));
    if (m_membersButton) {
        const bool showMembers = chat->type != QStringLiteral("saved")
            && !chat->members.isEmpty()
            && (canCreateTasks() || isAdmin());
        m_membersButton->setVisible(showMembers);
        m_membersButton->setEnabled(showMembers);
    }
    updateSavedNotice();
}

void ChatPage::updateSavedNotice()
{
    const Chat *chat = findChat(m_currentChatId);
    const bool saved = chat && chat->type == QStringLiteral("saved");
    if (m_savedNoticeRow) {
        m_savedNoticeRow->setVisible(saved);
    }
    if (m_savedNotice) {
        m_savedNotice->setText(QString::fromUtf8(kRetentionNotice));
        QString tooltip = QString::fromUtf8(kRetentionNotice);
        if (!m_retentionNotice.isEmpty()) {
            tooltip += QStringLiteral("\n\nСервер: %1").arg(m_retentionNotice);
        }
        m_savedNotice->setToolTip(tooltip);
    }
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
        text += QStringLiteral(" | нужна полная синхронизация");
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
    const bool hasChat = m_active && !m_currentChatId.isEmpty();
    const bool hasText = !m_composer->toPlainText().trimmed().isEmpty();
    const bool hasReady = hasChat && readyAttachmentCount(m_currentChatId) > 0;
    m_sendButton->setEnabled(hasChat && (hasText || hasReady));
    if (m_attachButton) {
        m_attachButton->setEnabled(hasChat);
    }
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
    updateAttachmentBar();
    updateComposerState();

    if (chat->type == QStringLiteral("saved")) {
        ensureSavedItemsRequested();
    }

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
            QStringLiteral("color: palette(text); padding: 4px;"));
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
                || message.type == QStringLiteral("file")
                || message.type == QStringLiteral("system")
                || !message.attachments.isEmpty())) {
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
                QStringLiteral("color: palette(text); padding: 24px;"));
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
        message.attachments = pendingMessage.attachments;
        message.attachmentCount = pendingMessage.attachments.size();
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
        systemLabel->setTextFormat(Qt::PlainText);
        systemLabel->setAlignment(Qt::AlignCenter);
        systemLabel->setWordWrap(true);
        systemLabel->setStyleSheet(
            QStringLiteral("color: palette(text); font-size: 11px; "
                           "padding: 2px 12px;"));
        return systemLabel;
    }

    if (message.type == QStringLiteral("task") && !message.isDeleted()) {
        return createTaskCard(message, pending);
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
        sender->setTextFormat(Qt::PlainText);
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
        reply->setTextFormat(Qt::PlainText);
        reply->setWordWrap(true);
        reply->setContextMenuPolicy(Qt::NoContextMenu);
        contentLayout->addWidget(reply);
    }

    QString bodyText;
    if (message.isDeleted()) {
        bodyText = QStringLiteral("Сообщение удалено");
    } else {
        bodyText = message.text;
        if (message.attachmentCount > 0 && message.attachments.isEmpty()) {
            if (!bodyText.isEmpty()) {
                bodyText += QLatin1Char('\n');
            }
            bodyText += QStringLiteral("[вложение]");
        }
        if (bodyText.isEmpty() && message.attachments.isEmpty()) {
            bodyText = QStringLiteral("(пустое сообщение)");
        }
    }

    if (!bodyText.isEmpty()) {
        auto *body = new QLabel(bodyText, bubble);
        body->setWordWrap(true);
        body->setTextFormat(Qt::PlainText);
        body->setTextInteractionFlags(Qt::TextSelectableByMouse);
        body->setContextMenuPolicy(Qt::NoContextMenu);
        if (message.isDeleted()) {
            body->setStyleSheet(QStringLiteral("font-style: italic;"));
        }
        contentLayout->addWidget(body);
    }

    if (!message.isDeleted()) {
        for (const Attachment &attachment : message.attachments) {
            contentLayout->addWidget(createAttachmentWidget(attachment, bubble));
        }
    }

    QString meta = formatMessageTime(message.createdAtMs);
    if (message.editedAtMs > 0 && !message.isDeleted()) {
        meta += QStringLiteral(" | изменено");
    }
    if (pending && pendingMessage) {
        if (pendingMessage->permanentFailure) {
            meta += QStringLiteral(" | не отправлено: ")
                + pendingMessage->lastError;
        } else if (pendingMessage->attempts > 0) {
            meta += QStringLiteral(" | повтор отправки…");
        } else {
            meta += QStringLiteral(" | отправка…");
        }
    } else if (own && isLastOwn && chat) {
        const QString readState = readStateFor(*chat, message);
        if (!readState.isEmpty()) {
            meta += QStringLiteral(" | ") + readState;
        }
    }

    auto *metaLabel = new QLabel(meta, bubble);
    metaLabel->setObjectName(QStringLiteral("meta"));
    metaLabel->setTextFormat(Qt::PlainText);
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
                QAction *openTaskAction = nullptr;
                QAction *createTaskAction = nullptr;
                QAction *rdpAction = nullptr;
                if (message.type == QStringLiteral("task")) {
                    const Task cardTask = taskForMessage(message);
                    if (cardTask.isValid()) {
                        openTaskAction = menu.addAction(
                            QStringLiteral("Открыть задание"));
                    }
                } else if (canCreateTasks() && !pending
                           && !message.isDeleted()) {
                    QString assigneeId = message.senderId;
                    const Chat *messageChat = findChat(message.chatId);
                    if (messageChat
                        && messageChat->type == QStringLiteral("direct")) {
                        const QString peer = directPeerId(*messageChat);
                        if (!peer.isEmpty()) {
                            assigneeId = peer;
                        }
                    }
                    if (!assigneeId.isEmpty()) {
                        menu.addSeparator();
                        createTaskAction = menu.addAction(
                            QStringLiteral("Создать задание"));
                    }
                }
                if (isAdmin() && !message.senderId.isEmpty()
                    && message.senderId != m_currentUserId) {
                    if (!createTaskAction) {
                        menu.addSeparator();
                    }
                    rdpAction = menu.addAction(
                        QStringLiteral("Подключиться RDP"));
                }
                QAction *saveAction = nullptr;
                QAction *unsaveAction = nullptr;
                if (!pending && !message.isDeleted()) {
                    const Chat *messageChat = findChat(message.chatId);
                    if (!messageChat
                        || messageChat->type != QStringLiteral("saved")) {
                        saveAction = menu.addAction(
                            QStringLiteral("Сохранить в Избранное"));
                        saveAction->setEnabled(
                            !message.text.trimmed().isEmpty()
                            || !message.attachments.isEmpty());
                    }
                    const QString savedId = savedIdForMessage(message.id);
                    if (!savedId.isEmpty()) {
                        unsaveAction = menu.addAction(
                            QStringLiteral("Удалить из Избранного"));
                    }
                }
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
                } else if (openTaskAction && chosen == openTaskAction) {
                    const Task cardTask = taskForMessage(message);
                    if (cardTask.isValid()) {
                        emit taskOpenRequested(cardTask);
                    }
                } else if (createTaskAction && chosen == createTaskAction) {
                    startTaskCreationForMessage(message);
                } else if (rdpAction && chosen == rdpAction) {
                    requestRdp(message.senderId,
                               userDisplayName(message.senderId));
                } else if (saveAction && chosen == saveAction) {
                    saveMessageToFavorites(message);
                } else if (unsaveAction && chosen == unsaveAction) {
                    unsaveItem(savedIdForMessage(message.id));
                } else if (retryAction && chosen == retryAction) {
                    retryPendingMessage(message.clientMsgId);
                } else if (deleteAction && chosen == deleteAction) {
                    deletePendingMessage(message.clientMsgId);
                }
            });

    return row;
}

QWidget *ChatPage::createAttachmentWidget(const Attachment &attachment,
                                          QWidget *parent)
{
    auto *card = new QFrame(parent);
    card->setObjectName(QStringLiteral("attachmentCard"));
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(8, 7, 8, 7);
    layout->setSpacing(5);

    if (attachment.isImage() && attachment.thumbnailAvailable
        && !attachment.isDeleted()) {
        const QPixmap thumbnail = m_thumbnails.value(attachment.id);
        if (!thumbnail.isNull()) {
            auto *preview = new QLabel(card);
            preview->setPixmap(thumbnail.scaled(360, 220, Qt::KeepAspectRatio,
                                                Qt::SmoothTransformation));
            preview->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            preview->setTextFormat(Qt::PlainText);
            layout->addWidget(preview);
        } else {
            requestThumbnail(attachment);
        }
    }

    auto *row = new QHBoxLayout;
    row->setSpacing(8);

    auto *iconLabel = new QLabel(card);
    iconLabel->setFixedSize(34, 34);
    iconLabel->setPixmap(attachmentIcon(attachment).pixmap(32, 32));
    iconLabel->setAlignment(Qt::AlignCenter);
    row->addWidget(iconLabel, 0, Qt::AlignTop);

    auto *textLayout = new QVBoxLayout;
    textLayout->setSpacing(1);
    auto *nameLabel = new QLabel(attachment.displayName(), card);
    nameLabel->setWordWrap(true);
    nameLabel->setTextFormat(Qt::PlainText);
    nameLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    nameLabel->setStyleSheet(QStringLiteral("font-weight: 600;"));
    textLayout->addWidget(nameLabel);

    QString detail = formatByteSize(attachment.size);
    if (!attachment.kind.isEmpty()) {
        detail += QStringLiteral(" | ") + attachment.kind;
    }
    auto *detailLabel = new QLabel(detail, card);
    detailLabel->setTextFormat(Qt::PlainText);
    detailLabel->setStyleSheet(QStringLiteral("color: palette(text); font-size: 10px;"));
    textLayout->addWidget(detailLabel);

    if (attachment.isDeleted()) {
        QString reason = attachment.deletedReason;
        if (reason == QStringLiteral("cleanup")) {
            reason = QStringLiteral("автоочистка");
        } else if (reason == QStringLiteral("quota_exceeded")) {
            reason = QStringLiteral("превышение квоты");
        } else if (reason == QStringLiteral("disk_pressure")) {
            reason = QStringLiteral("нехватка места на диске");
        } else if (reason == QStringLiteral("message_deleted")) {
            reason = QStringLiteral("сообщение удалено");
        } else if (reason == QStringLiteral("admin_override")) {
            reason = QStringLiteral("удалено администратором");
        } else if (reason == QStringLiteral("unlinked")) {
            reason = QStringLiteral("не привязано к сообщению");
        } else if (reason.isEmpty()) {
            reason = QStringLiteral("удалён");
        }
        auto *deletedLabel = new QLabel(
            QStringLiteral("Файл удалён: %1").arg(reason), card);
        deletedLabel->setWordWrap(true);
        deletedLabel->setTextFormat(Qt::PlainText);
        deletedLabel->setStyleSheet(QStringLiteral("color: #EF5350; font-size: 10px;"));
        textLayout->addWidget(deletedLabel);
    }
    row->addLayout(textLayout, 1);

    if (!attachment.isDeleted()) {
        auto *downloadButton = new QToolButton(card);
        downloadButton->setText(QStringLiteral("Скачать"));
        downloadButton->setToolTip(QStringLiteral("Сохранить в папку загрузок"));
        row->addWidget(downloadButton, 0, Qt::AlignTop);
        connect(downloadButton, &QToolButton::clicked, this,
                [this, attachment]() { downloadAttachment(attachment, false); });

        auto *saveAsButton = new QToolButton(card);
        saveAsButton->setText(QStringLiteral("Сохранить как…"));
        row->addWidget(saveAsButton, 0, Qt::AlignTop);
        connect(saveAsButton, &QToolButton::clicked, this,
                [this, attachment]() { downloadAttachment(attachment, true); });

        auto *menuButton = new QToolButton(card);
        menuButton->setText(QStringLiteral("…"));
        menuButton->setPopupMode(QToolButton::InstantPopup);
        auto *menu = new QMenu(menuButton);
        auto *saveFavorite = menu->addAction(
            QStringLiteral("Сохранить в Избранное"));
        connect(saveFavorite, &QAction::triggered, this,
                [this, attachment]() { saveAttachmentToFavorites(attachment); });
        const QString savedId = m_savedIdByAttachment.value(attachment.id);
        if (!savedId.isEmpty()) {
            auto *removeFavorite = menu->addAction(
                QStringLiteral("Удалить из Избранного"));
            connect(removeFavorite, &QAction::triggered, this,
                    [this, savedId]() { unsaveItem(savedId); });
        }
        menuButton->setMenu(menu);
        row->addWidget(menuButton, 0, Qt::AlignTop);
    }

    layout->addLayout(row);
    return card;
}

void ChatPage::requestThumbnail(const Attachment &attachment)
{
    if (!m_active || !attachment.isValid() || !attachment.isImage()
        || !attachment.thumbnailAvailable || attachment.isDeleted()) {
        return;
    }
    if (m_thumbnails.contains(attachment.id)
        || m_thumbnailRequests.contains(attachment.id)) {
        return;
    }
    m_thumbnailRequests.insert(attachment.id);
    m_api->fetchThumbnail(attachment.id, attachment.id);
}

void ChatPage::downloadAttachment(const Attachment &attachment, bool saveAs)
{
    if (!m_active || !attachment.isValid()) {
        return;
    }
    if (attachment.isDeleted()) {
        showStatus(QStringLiteral(
                       "Файл удалён автоочисткой и больше недоступен."),
                   7000);
        return;
    }

    QString destination;
    const QString fileName = sanitizeFileName(attachment.filename);
    if (saveAs) {
        destination = QFileDialog::getSaveFileName(
            this, QStringLiteral("Сохранить файл"), fileName);
        if (destination.isEmpty()) {
            return;
        }
    } else {
        QString directory =
            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        if (directory.isEmpty()) {
            directory = QDir::homePath();
        }
        if (!QDir().mkpath(directory)) {
            showStatus(QStringLiteral(
                           "Не удалось открыть папку загрузок."),
                       7000);
            return;
        }
        destination = uniqueDownloadPath(directory, fileName);
    }

    const QString localId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_downloadPercents.insert(localId, 0);
    m_api->downloadFile(attachment.id, destination, localId);
    showStatus(QStringLiteral("Скачивание «%1»…").arg(attachment.displayName()),
               4000);
}

QString ChatPage::savedIdForMessage(const QString &messageId) const
{
    return m_savedIdByMessage.value(messageId);
}

void ChatPage::saveMessageToFavorites(const Message &message)
{
    if (!m_active || message.id.isEmpty()) {
        return;
    }
    QStringList attachmentIds;
    for (const Attachment &attachment : message.attachments) {
        if (attachment.isValid() && !attachment.isDeleted()) {
            attachmentIds.append(attachment.id);
        }
    }
    if (attachmentIds.size() > kMaxAttachments) {
        attachmentIds = attachmentIds.mid(0, kMaxAttachments);
    }
    m_api->saveMessage(message.id, attachmentIds);
    showStatus(QStringLiteral("Сохранение в «Избранное»…"), 3000);
}

void ChatPage::saveAttachmentToFavorites(const Attachment &attachment)
{
    if (!m_active || !attachment.isValid() || attachment.isDeleted()) {
        return;
    }
    m_api->saveFile(attachment.id);
    showStatus(QStringLiteral("Сохранение файла в «Избранное»…"), 3000);
}

void ChatPage::unsaveItem(const QString &savedId)
{
    if (!m_active || savedId.isEmpty()) {
        return;
    }
    m_api->unsave(savedId);
    showStatus(QStringLiteral("Удаление из «Избранного»…"), 3000);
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

bool ChatPage::canCreateTasks() const
{
    return m_currentRole == QStringLiteral("manager")
        || m_currentRole == QStringLiteral("admin");
}

bool ChatPage::isAdmin() const
{
    return m_currentRole == QStringLiteral("admin");
}

QString ChatPage::directPeerId(const Chat &chat) const
{
    if (chat.type != QStringLiteral("direct")) {
        return QString();
    }
    for (const ChatMember &member : chat.members) {
        if (!member.userId.isEmpty() && member.userId != m_currentUserId) {
            return member.userId;
        }
    }
    return QString();
}

QString ChatPage::userDisplayName(const QString &userId) const
{
    if (userId.isEmpty()) {
        return QStringLiteral("Пользователь");
    }
    if (userId == m_currentUserId) {
        return m_currentDisplayName.isEmpty()
            ? QStringLiteral("Вы")
            : m_currentDisplayName;
    }
    const auto userIt = m_users.constFind(userId);
    if (userIt != m_users.cend() && userIt->isValid()) {
        return userIt->displayName();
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

void ChatPage::addTaskActionsToMenu(QMenu *menu, const QString &chatId,
                                    const QString &assigneeId,
                                    const QString &sourceMessageId,
                                    const QString &assigneeName)
{
    if (!menu || assigneeId.isEmpty()) {
        return;
    }
    const QString displayName = assigneeName.isEmpty()
        ? userDisplayName(assigneeId)
        : assigneeName;
    if (canCreateTasks()) {
        QAction *taskAction = menu->addAction(
            QStringLiteral("Создать задание"));
        taskAction->setToolTip(
            QStringLiteral("Исполнитель: %1").arg(displayName));
        connect(taskAction, &QAction::triggered, this,
                [this, chatId, assigneeId, sourceMessageId, displayName]() {
                    if (!sourceMessageId.isEmpty()) {
                        startTaskDialog(chatId.isEmpty() ? m_currentChatId
                                                         : chatId,
                                        sourceMessageId, assigneeId,
                                        displayName);
                    } else {
                        startTaskCreationForUser(assigneeId, displayName);
                    }
                });
    }
    if (isAdmin()) {
        QAction *rdpAction = menu->addAction(
            QStringLiteral("Подключиться RDP"));
        connect(rdpAction, &QAction::triggered, this,
                [this, assigneeId, displayName]() {
                    requestRdp(assigneeId, displayName);
                });
    }
}

void ChatPage::startTaskCreationForMessage(const Message &message)
{
    if (!canCreateTasks()) {
        return;
    }
    const Chat *chat = findChat(message.chatId);
    if (!chat) {
        showStatus(QStringLiteral("Чат задания недоступен."), 6000);
        return;
    }
    QString assigneeId = message.senderId;
    QString sourceMessageId = message.id;
    if (chat->type == QStringLiteral("direct")) {
        const QString peer = directPeerId(*chat);
        if (!peer.isEmpty()) {
            assigneeId = peer;
        }
        // В 1:1 исходное сообщение не обязательно; сохраняем его только если
        // оно принадлежит исполнителю, чтобы сервер не проверял чужой контекст.
        if (message.senderId != assigneeId) {
            sourceMessageId.clear();
        }
    }
    if (assigneeId.isEmpty()) {
        showStatus(QStringLiteral(
                       "Не удалось определить исполнителя по сообщению."),
                   7000);
        return;
    }
    startTaskDialog(chat->id, sourceMessageId, assigneeId,
                    userDisplayName(assigneeId));
}

void ChatPage::startTaskCreationForUser(const QString &userId,
                                        const QString &userName)
{
    if (!m_active || !canCreateTasks() || userId.isEmpty()) {
        return;
    }
    const QString displayName = userName.isEmpty()
        ? userDisplayName(userId)
        : userName;

    for (const Chat &chat : m_chats) {
        if (chat.type == QStringLiteral("direct")
            && directPeerId(chat) == userId) {
            selectChat(chat.id);
            startTaskDialog(chat.id, QString(), userId, displayName);
            return;
        }
    }

    // Задание всегда публикуется в чате. Если прямого чата ещё нет, сначала
    // идемпотентно создаём его, затем открываем форму.
    m_pendingTaskAssigneeId = userId;
    m_pendingTaskAssigneeName = displayName;
    showStatus(QStringLiteral("Открытие личного чата с %1…")
                   .arg(displayName),
               5000);
    m_api->createDirectChat(userId);
}

void ChatPage::startTaskDialog(const QString &chatId,
                               const QString &sourceMessageId,
                               const QString &assigneeId,
                               const QString &assigneeName)
{
    if (!m_active || !canCreateTasks() || chatId.isEmpty()
        || assigneeId.isEmpty()) {
        return;
    }
    TaskDialog dialog(m_api, chatId, sourceMessageId, assigneeId,
                      assigneeName, this);
    if (dialog.exec() == QDialog::Accepted) {
        showStatus(QStringLiteral("Задание выдано."), 4000);
    }
}

Task ChatPage::taskForMessage(const Message &message) const
{
    if (message.hasTask && message.task.isValid()) {
        return message.task;
    }
    if (!message.taskId.isEmpty()) {
        return m_tasks.value(message.taskId);
    }
    return Task();
}

QWidget *ChatPage::createTaskCard(const Message &message, bool)
{
    const Task task = taskForMessage(message);
    const bool hasTask = task.isValid();
    const QString priority = hasTask ? task.priority
                                     : QStringLiteral("normal");
    const bool overdue = hasTask && TaskRules::isTaskOverdue(task);
    const bool dark = palette().color(QPalette::Window).lightness() < 128;

    auto *row = new QWidget(m_messagesWidget);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 2, 0, 2);
    rowLayout->setSpacing(0);

    auto *card = new QFrame(row);
    card->setObjectName(QStringLiteral("taskCard"));
    card->setMaximumWidth(600);
    auto *cardLayout = new QHBoxLayout(card);
    cardLayout->setContentsMargins(0, 0, 0, 0);
    cardLayout->setSpacing(0);

    auto *stripe = new QFrame(card);
    stripe->setFixedWidth(6);
    stripe->setStyleSheet(
        QStringLiteral("background: %1; border-top-left-radius: 8px; "
                       "border-bottom-left-radius: 8px;")
            .arg(TaskRules::priorityColor(priority)));
    cardLayout->addWidget(stripe);

    auto *content = new QWidget(card);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(4);

    auto *topRow = new QHBoxLayout;
    topRow->setSpacing(6);
    auto *kindLabel = new QLabel(QStringLiteral("ЗАДАНИЕ"), content);
    kindLabel->setStyleSheet(
        QStringLiteral("color: palette(text); font-size: 10px; "
                       "font-weight: 600; letter-spacing: 1px;"));
    topRow->addWidget(kindLabel);
    auto *priorityLabel = new QLabel(
        hasTask ? TaskRules::priorityLabel(priority)
                : QStringLiteral("Задание"),
        content);
    priorityLabel->setStyleSheet(
        QStringLiteral("background: %1; color: %2; border-radius: 4px; "
                       "padding: 1px 6px; font-size: 10px; font-weight: 600;")
            .arg(hasTask ? TaskRules::priorityColor(priority)
                         : QStringLiteral("#8A8F98"),
                 hasTask ? TaskRules::priorityTextColor(priority)
                         : QStringLiteral("#FFFFFF")));
    topRow->addWidget(priorityLabel);
    if (overdue) {
        auto *overdueLabel = new QLabel(QStringLiteral("Просрочено"), content);
        overdueLabel->setObjectName(QStringLiteral("taskOverdueBadge"));
        overdueLabel->setStyleSheet(
            QStringLiteral("background: #B3261E; color: white; "
                           "border-radius: 4px; padding: 1px 6px; "
                           "font-size: 10px; font-weight: 600;"));
        topRow->addWidget(overdueLabel);
    }
    topRow->addStretch(1);
    layout->addLayout(topRow);

    auto *title = new QLabel(
        hasTask ? task.title : QStringLiteral("Карточка задания"),
        content);
    title->setWordWrap(true);
    title->setTextFormat(Qt::PlainText);
    title->setTextInteractionFlags(Qt::TextSelectableByMouse);
    title->setStyleSheet(
        QStringLiteral("font-size: 14px; font-weight: 600;"));
    layout->addWidget(title);

    const QString assignee = hasTask
        ? userDisplayName(task.assigneeId)
        : QString();
    auto *assigneeLabel = new QLabel(
        assignee.isEmpty() ? QStringLiteral("Исполнитель: —")
                           : QStringLiteral("Исполнитель: ") + assignee,
        content);
    assigneeLabel->setTextFormat(Qt::PlainText);
    assigneeLabel->setStyleSheet(
        QStringLiteral("color: palette(text); font-size: 11px;"));
    layout->addWidget(assigneeLabel);

    auto *metaRow = new QHBoxLayout;
    metaRow->setSpacing(8);
    auto *dueLabel = new QLabel(
        hasTask ? TaskRules::dueSummary(task)
                : QStringLiteral("Срок не указан"),
        content);
    dueLabel->setTextFormat(Qt::PlainText);
    dueLabel->setStyleSheet(
        QStringLiteral("color: %1; font-size: 11px; font-weight: 600;")
            .arg(priority == QStringLiteral("urgent")
                     ? QStringLiteral("#B3261E")
                     : (dark ? QStringLiteral("#D8C47A")
                             : QStringLiteral("#6B5500"))));
    metaRow->addWidget(dueLabel);
    auto *statusLabel = new QLabel(
        hasTask ? TaskRules::statusLabel(task.status)
                : QStringLiteral("Новое"),
        content);
    statusLabel->setTextFormat(Qt::PlainText);
    statusLabel->setStyleSheet(
        QStringLiteral("color: palette(text); font-size: 11px;"));
    metaRow->addWidget(statusLabel);
    metaRow->addStretch(1);

    auto *openButton = new QPushButton(QStringLiteral("Открыть"), content);
    openButton->setEnabled(hasTask);
    openButton->setToolTip(
        QStringLiteral("Открыть задание в разделе «Задания»"));
    metaRow->addWidget(openButton);
    layout->addLayout(metaRow);

    if (hasTask) {
        connect(openButton, &QPushButton::clicked, this, [this, task]() {
            emit taskOpenRequested(task);
        });
    }

    cardLayout->addWidget(content, 1);
    rowLayout->addWidget(card);
    rowLayout->addStretch(1);
    return row;
}

void ChatPage::handleTasksReceived(const QString &, const QVector<Task> &tasks,
                                   bool, const QString &)
{
    if (!m_active) {
        return;
    }
    for (const Task &task : tasks) {
        if (task.isValid()) {
            mergeTask(task);
            if (task.chatId == m_currentChatId) {
                updateTaskCardMessages(task);
            }
        }
    }
    scheduleTaskBadgeRefresh();
}

void ChatPage::handleTaskCreated(const QString &, const Task &task,
                                 const Message &card, qint64 seq)
{
    if (!m_active || !task.isValid()) {
        return;
    }
    mergeTask(task);
    Message message = card;
    if (message.isValid()) {
        message.task = task;
        message.hasTask = true;
        message.taskId = task.id;
        if (message.type.isEmpty()) {
            message.type = QStringLiteral("task");
        }
        if (message.chatId.isEmpty()) {
            message.chatId = task.chatId;
        }
        upsertMessage(message);
        m_cache->saveMessage(message);
        Chat *chat = findChat(message.chatId);
        if (chat
            && (!chat->hasLastMessage || message.seq >= chat->lastMessage.seq)) {
            chat->lastMessage = message;
            chat->hasLastMessage = true;
            chat->lastMessageAtMs = message.createdAtMs;
            m_cache->saveChat(*chat);
        }
        if (message.chatId == m_currentChatId) {
            renderMessages(true);
        }
        updateChatList();
    }
    updateTaskCardMessages(task);
    scheduleTaskBadgeRefresh();

    if (task.creatorId == m_currentUserId) {
        const QString key = QStringLiteral("task.created:%1:%2")
                                .arg(task.id)
                                .arg(seq > 0 ? QString::number(seq)
                                             : QString::number(task.createdAtMs));
        notifyTask(key, QStringLiteral("Задание выдано"),
                   task.title + QStringLiteral("\nИсполнитель: ")
                       + userDisplayName(task.assigneeId),
                   false);
    }
}

void ChatPage::handleTaskUpdated(const Task &task)
{
    if (!m_active || !task.isValid()) {
        return;
    }
    mergeTask(task);
    updateTaskCardMessages(task);
    scheduleTaskBadgeRefresh();
}

void ChatPage::mergeTask(const Task &task)
{
    if (!task.isValid()) {
        return;
    }
    if (!m_tasks.contains(task.id)) {
        m_tasks.insert(task.id, task);
        return;
    }
    Task merged = task;
    const Task previous = m_tasks.value(task.id);
    if (merged.events.isEmpty()) {
        merged.events = previous.events;
    }
    if (merged.title.isEmpty()) {
        merged.title = previous.title;
    }
    if (merged.chatId.isEmpty()) {
        merged.chatId = previous.chatId;
    }
    if (merged.description.isEmpty()) {
        merged.description = previous.description;
    }
    m_tasks.insert(task.id, merged);
}

void ChatPage::updateTaskCardMessages(const Task &task)
{
    if (!task.isValid()) {
        return;
    }
    bool changedCurrent = false;
    QVector<Message> &messages = m_messages[task.chatId];
    for (Message &message : messages) {
        if (message.type != QStringLiteral("task")) {
            continue;
        }
        const bool matches = message.taskId == task.id
            || message.id == task.taskCardMessageId
            || (message.hasTask && message.task.id == task.id);
        if (!matches) {
            continue;
        }
        message.task = task;
        message.hasTask = true;
        message.taskId = task.id;
        m_cache->saveMessage(message);
        if (task.chatId == m_currentChatId) {
            changedCurrent = true;
        }
    }
    Chat *chat = findChat(task.chatId);
    if (chat && chat->hasLastMessage
        && (chat->lastMessage.taskId == task.id
            || chat->lastMessage.id == task.taskCardMessageId)) {
        chat->lastMessage.task = task;
        chat->lastMessage.hasTask = true;
        chat->lastMessage.taskId = task.id;
        m_cache->saveChat(*chat);
    }
    if (changedCurrent) {
        renderMessages(false);
    }
    updateChatList();
}

void ChatPage::scheduleTaskBadgeRefresh()
{
    if (m_taskBadgeTimer && !m_taskBadgeTimer->isActive()) {
        m_taskBadgeTimer->start();
    }
}

void ChatPage::updateTaskBadge()
{
    int count = 0;
    for (auto it = m_tasks.cbegin(); it != m_tasks.cend(); ++it) {
        if (it->assigneeId == m_currentUserId && !it->isTerminal()) {
            ++count;
        }
    }
    if (count != m_taskBadgeCount) {
        m_taskBadgeCount = count;
        emit taskBadgeChanged(count);
    }
}

void ChatPage::notifyTask(const QString &key, const QString &title,
                          const QString &text, bool urgent)
{
    if (!m_active) {
        return;
    }
    if (!key.isEmpty()) {
        if (m_taskNotifySeen.contains(key)) {
            return;
        }
        m_taskNotifySeen.insert(key);
        if (m_taskNotifySeen.size() > 1000) {
            m_taskNotifySeen.clear();
        }
    }
    // Не спамим одинаковыми событиями подряд; разные события задания
    // (создано → статус → отменено) проходят.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 last = m_lastTaskNotifyMs.value(key, 0);
    if (last > 0 && now - last < 1500) {
        return;
    }
    m_lastTaskNotifyMs.insert(key, now);
    if (m_lastTaskNotifyMs.size() > 500) {
        m_lastTaskNotifyMs.clear();
        m_lastTaskNotifyMs.insert(key, now);
    }

    showTaskNotice(title, text, urgent);
    emit taskNotification(title, text, urgent);
    showStatus(text.isEmpty() ? title : title + QStringLiteral(": ") + text,
               urgent ? 10000 : 7000);
}

void ChatPage::showTaskNotice(const QString &title, const QString &text,
                              bool urgent)
{
    if (!m_taskNoticeRow || !m_taskNoticeLabel) {
        return;
    }
    m_taskNoticeLabel->setText(
        text.isEmpty() ? title : title + QStringLiteral("\n") + text);
    m_taskNoticeLabel->setStyleSheet(
        urgent
            ? QStringLiteral("background: #FDE7E9; color: #7A1C1C; "
                             "border: 1px solid #E0A0A5; border-radius: 6px; "
                             "padding: 7px 10px;")
            : QStringLiteral("background: #FFF4D6; color: #5A4300; "
                             "border: 1px solid #E3C46A; border-radius: 6px; "
                             "padding: 7px 10px;"));
    m_taskNoticeRow->show();
    if (m_taskNoticeTimer) {
        m_taskNoticeTimer->start();
    }
}

void ChatPage::showMembersMenu()
{
    if (!m_active) {
        return;
    }
    Chat *chat = findChat(m_currentChatId);
    if (!chat) {
        return;
    }
    if (!canCreateTasks() && !isAdmin()) {
        showStatus(QStringLiteral(
                       "Задания и RDP доступны руководителю/администратору."),
                   5000);
        return;
    }

    QMenu menu(this);
    int added = 0;
    for (const ChatMember &member : chat->members) {
        if (member.userId.isEmpty() || member.userId == m_currentUserId) {
            continue;
        }
        const QString name = userDisplayName(member.userId);
        QMenu *memberMenu = menu.addMenu(name);
        addTaskActionsToMenu(memberMenu, chat->id, member.userId, QString(),
                             name);
        ++added;
    }
    if (added == 0) {
        showStatus(QStringLiteral("В чате нет других участников."), 5000);
        return;
    }
    menu.exec(m_membersButton->mapToGlobal(
        QPoint(0, m_membersButton->height())));
}

void ChatPage::requestRdp(const QString &userId, const QString &userName)
{
    if (!m_active || !isAdmin() || userId.isEmpty()) {
        return;
    }
    RdpIntent intent;
    intent.userName = userName.isEmpty() ? userDisplayName(userId) : userName;
    m_rdpIntents.insert(userId, intent);
    showStatus(QStringLiteral("Получение RDP-данных: %1…")
                   .arg(intent.userName),
               5000);
    m_api->getSupportInfo(userId);
}

void ChatPage::handleSupportInfoReceived(const QString &userId,
                                         const QJsonObject &info)
{
    if (!m_active || !m_rdpIntents.contains(userId)) {
        return;
    }
    RdpIntent intent = m_rdpIntents.value(userId);
    const QString name = info.value(QStringLiteral("full_name")).toString();
    if (!name.isEmpty()) {
        intent.userName = name;
    }
    const bool enabled =
        info.value(QStringLiteral("rdp_enabled")).toBool();
    const QString host =
        info.value(QStringLiteral("rdp_host")).toString().trimmed();
    const bool available = info.value(QStringLiteral("available")).toBool();
    int port = info.value(QStringLiteral("rdp_port")).toInt();
    if (port <= 0) {
        port = 3389;
    }
    const QString hostname =
        info.value(QStringLiteral("hostname")).toString();
    const QString lastIp = info.value(QStringLiteral("last_ip")).toString();
    const QString instructions =
        info.value(QStringLiteral("instructions")).toString();

    if (!enabled) {
        m_rdpIntents.remove(userId);
        QMessageBox::information(
            this, QStringLiteral("RDP не разрешён"),
            QStringLiteral("Пользователь %1 не дал согласие на RDP "
                           "(rdp_enabled=false). Подключение не запускается.")
                .arg(intent.userName));
        return;
    }
    if (!available || host.isEmpty()) {
        m_rdpIntents.remove(userId);
        QMessageBox::information(
            this, QStringLiteral("RDP не настроен"),
            QStringLiteral("Для пользователя %1 не задан rdp_host или RDP "
                           "недоступен. Подключение не запускается.")
                .arg(intent.userName));
        return;
    }

    QString launchError;
    const RdpController::Launch launch =
        RdpController::prepareForCurrentPlatform(host, port, &launchError);
    if (!launch.isValid()) {
        m_rdpIntents.remove(userId);
        QMessageBox::warning(
            this, QStringLiteral("RDP-клиент не найден"),
            launchError + QStringLiteral("\n\nRDP-трафик не пойдёт через "
                                         "мессенджер: приложение только "
                                         "запускает системный клиент."));
        return;
    }
    intent.host = host;
    intent.port = port;
    intent.client = RdpController::clientId(launch.client);
    intent.launch = launch;
    m_rdpIntents.insert(userId, intent);

    QString details = QStringLiteral(
        "Пользователь: %1\nАдрес: %2\nКлиент: %3")
        .arg(intent.userName, RdpController::formatEndpoint(host, port),
             RdpController::clientDisplayName(launch.client));
    if (!hostname.isEmpty()) {
        details += QStringLiteral("\nКомпьютер: ") + hostname;
    }
    if (!lastIp.isEmpty()) {
        details += QStringLiteral("\nПоследний IP: ") + lastIp;
    }
    if (!instructions.isEmpty()) {
        details += QStringLiteral("\n\n") + instructions;
    }
    details += QStringLiteral(
        "\n\nRDP-трафик идёт напрямую по LAN, минуя сервер мессенджера. "
        "Пароль Windows не сохраняется и не передаётся. Продолжить?");

    if (QMessageBox::question(this, QStringLiteral("Подключиться RDP"),
                              details,
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No)
        != QMessageBox::Yes) {
        m_rdpIntents.remove(userId);
        return;
    }

    showStatus(QStringLiteral("Фиксация RDP-аудита…"), 4000);
    m_api->recordRdpAudit(userId, host, port, intent.client);
}

void ChatPage::handleRdpAuditRecorded(const QString &userId,
                                      const QJsonObject &entry)
{
    if (!m_rdpIntents.contains(userId)) {
        return;
    }
    const RdpIntent intent = m_rdpIntents.take(userId);
    QString launchError;
    if (!RdpController::launch(intent.launch, &launchError)) {
        QMessageBox::warning(this, QStringLiteral("RDP"),
                             launchError
                                 + QStringLiteral("\n\nУстановите системный "
                                                  "RDP-клиент и повторите."));
        return;
    }
    const QString auditId = entry.value(QStringLiteral("id")).toString();
    showStatus(QStringLiteral("RDP: %1:%2, аудит %3")
                   .arg(intent.host)
                   .arg(intent.port)
                   .arg(auditId.isEmpty() ? QStringLiteral("записан")
                                          : auditId.left(8)),
               8000);
}

void ChatPage::sendComposerText()
{
    if (!m_active || m_currentChatId.isEmpty() || !m_composer) {
        return;
    }
    const QString text = m_composer->toPlainText();
    const int inProgress = uploadingCount(m_currentChatId);
    if (inProgress > 0) {
        showStatus(QStringLiteral(
                       "Дождитесь завершения загрузки файлов (%1) или отмените её.")
                       .arg(inProgress),
                   6000);
        return;
    }

    QVector<Attachment> attachments = readyAttachments(m_currentChatId);
    QStringList attachmentIds;
    for (const Attachment &attachment : attachments) {
        attachmentIds.append(attachment.id);
    }

    if (text.trimmed().isEmpty() && attachmentIds.isEmpty()) {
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
    clearReadyAttachments(m_currentChatId);
    updateAttachmentBar();
    queueMessage(text, replyToId, attachmentIds, attachments);
}

void ChatPage::queueMessage(const QString &text, const QString &replyToId,
                            const QStringList &attachmentIds,
                            const QVector<Attachment> &attachments)
{
    PendingMessage pending;
    pending.clientMsgId =
        QUuid::createUuid().toString(QUuid::WithoutBraces);
    pending.chatId = m_currentChatId;
    pending.text = text;
    pending.replyToId = replyToId;
    pending.attachmentIds = attachmentIds;
    pending.attachments = attachments;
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
                       pending->replyToId, pending->attachmentIds);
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

void ChatPage::pickFiles()
{
    if (!m_active || m_currentChatId.isEmpty()) {
        return;
    }
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Прикрепить файлы"), QDir::homePath(),
        QStringLiteral("Все файлы (*)"));
    if (!paths.isEmpty()) {
        attachFiles(paths);
    }
}

void ChatPage::attachFiles(const QStringList &paths)
{
    if (!m_active || m_currentChatId.isEmpty() || paths.isEmpty()) {
        return;
    }

    int existing = 0;
    for (const UploadTask &task : m_uploads) {
        if (task.chatId == m_currentChatId) {
            ++existing;
        }
    }
    int remaining = kMaxAttachments - existing;
    if (remaining <= 0) {
        showStatus(QStringLiteral(
                       "К сообщению можно прикрепить не более %1 файлов.")
                       .arg(kMaxAttachments),
                   7000);
        return;
    }

    const QString chatId = m_currentChatId;
    int added = 0;
    for (const QString &path : paths) {
        if (remaining <= 0) {
            break;
        }
        const QFileInfo info(path);
        if (!info.exists() || !info.isFile() || info.size() <= 0) {
            showStatus(QStringLiteral("Файл «%1» пуст или недоступен.")
                           .arg(info.fileName()),
                       6000);
            continue;
        }

        UploadTask task;
        task.localId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        task.chatId = chatId;
        task.filePath = info.absoluteFilePath();
        task.fileName = info.fileName();
        task.size = info.size();
        task.mime = QMimeDatabase().mimeTypeForFile(task.filePath).name();
        if (task.mime.isEmpty()) {
            task.mime = QStringLiteral("application/octet-stream");
        }
        task.hashing = true;
        m_uploads.append(task);
        --remaining;
        ++added;

        const QString localId = task.localId;
        auto *watcher = new QFutureWatcher<HashResult>(this);
        connect(watcher, &QFutureWatcher<HashResult>::finished, this,
                [this, watcher, localId]() {
                    const HashResult result = watcher->result();
                    watcher->deleteLater();
                    UploadTask *upload = findUpload(localId);
                    if (!upload || upload->canceled) {
                        return;
                    }
                    upload->hashing = false;
                    if (!result.ok) {
                        upload->failed = true;
                        upload->error = QStringLiteral(
                            "Не удалось прочитать файл: %1")
                                            .arg(result.error);
                        updateAttachmentBar();
                        showStatus(QStringLiteral("Файл не добавлен: %1")
                                       .arg(upload->error),
                                   8000);
                        return;
                    }
                    upload->sha256 = QString::fromLatin1(result.sha256);
                    startUploadForTask(localId);
                });
        watcher->setFuture(QtConcurrent::run(
            [path = task.filePath]() { return hashFileSha256(path); }));
    }

    updateAttachmentBar();
    updateComposerState();
    if (added > 0) {
        showStatus(QStringLiteral("Подготовка файлов: %1").arg(added), 3000);
    }
}

void ChatPage::startUploadForTask(const QString &localId)
{
    UploadTask *task = findUpload(localId);
    if (!task || !m_active) {
        return;
    }
    task->failed = false;
    task->error.clear();
    task->inFlight = false;
    task->sentBytes = 0;
    task->receivedBytes = 0;
    task->uploadId.clear();
    task->slotReserved = false;
    task->queued = true;
    updateAttachmentBar();
    startQueuedUploads();
}

void ChatPage::startQueuedUploads()
{
    if (!m_active) {
        return;
    }
    // Сервер разрешает 3 одновременные загрузки на пользователя.
    for (UploadTask &task : m_uploads) {
        if (activeUploadSlots() >= 3) {
            break;
        }
        if (!task.queued || task.hashing || task.ready || task.failed
            || task.canceled || task.slotReserved) {
            continue;
        }
        task.queued = false;
        task.slotReserved = true;
        m_api->startUpload(task.fileName, task.size, task.sha256, task.mime,
                          task.localId);
    }
    updateAttachmentBar();
}

int ChatPage::activeUploadSlots() const
{
    int count = 0;
    for (const UploadTask &task : m_uploads) {
        if (task.slotReserved && !task.ready && !task.failed && !task.canceled) {
            ++count;
        }
    }
    return count;
}

void ChatPage::uploadNextChunk(const QString &localId)
{
    UploadTask *task = findUpload(localId);
    if (!task || !m_active || task->failed || task->ready || task->canceled
        || task->uploadId.isEmpty()) {
        return;
    }

    if (task->sentBytes >= task->size) {
        task->inFlight = true;
        updateAttachmentBar();
        m_api->completeUpload(task->localId, task->uploadId, task->sha256);
        return;
    }

    const qint64 chunkSize = qBound<qint64>(
        qint64(1),
        task->chunkSize > 0 ? task->chunkSize : qint64(kDefaultChunkSize),
        qint64(16 * 1024 * 1024));
    const qint64 remaining = task->size - task->sentBytes;
    const qint64 toRead = qMin(chunkSize, remaining);

    QFile file(task->filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        task->failed = true;
        task->slotReserved = false;
        task->error = QStringLiteral("Не удалось открыть файл: %1")
                          .arg(file.errorString());
        updateAttachmentBar();
        startQueuedUploads();
        return;
    }
    if (!file.seek(task->sentBytes)) {
        task->failed = true;
        task->slotReserved = false;
        task->error = QStringLiteral("Не удалось прочитать файл.");
        updateAttachmentBar();
        startQueuedUploads();
        return;
    }
    const QByteArray data = file.read(toRead);
    if (data.size() != toRead) {
        task->failed = true;
        task->slotReserved = false;
        task->error = QStringLiteral("Файл изменился во время загрузки.");
        updateAttachmentBar();
        startQueuedUploads();
        return;
    }

    task->inFlight = true;
    updateAttachmentBar();
    m_api->uploadChunk(task->localId, task->uploadId, task->sentBytes, data,
                       task->size);
}

void ChatPage::cancelUploadTask(const QString &localId)
{
    UploadTask *task = findUpload(localId);
    if (!task) {
        return;
    }
    const QString uploadId = task->uploadId;
    const bool wasReady = task->ready;
    if (!uploadId.isEmpty()) {
        m_api->cancelUpload(localId, uploadId);
    }
    removeUploadTask(localId);
    updateAttachmentBar();
    updateComposerState();
    startQueuedUploads();
    showStatus(wasReady ? QStringLiteral("Файл убран из сообщения.")
                        : QStringLiteral("Загрузка файла отменена."),
               4000);
}

void ChatPage::retryUploadTask(const QString &localId)
{
    UploadTask *task = findUpload(localId);
    if (!task || !m_active) {
        return;
    }
    if (task->sha256.isEmpty()) {
        task->failed = false;
        task->error.clear();
        task->hashing = true;
        updateAttachmentBar();
        auto *watcher = new QFutureWatcher<HashResult>(this);
        const QString path = task->filePath;
        connect(watcher, &QFutureWatcher<HashResult>::finished, this,
                [this, watcher, localId]() {
                    const HashResult result = watcher->result();
                    watcher->deleteLater();
                    UploadTask *upload = findUpload(localId);
                    if (!upload || upload->canceled) {
                        return;
                    }
                    upload->hashing = false;
                    if (!result.ok) {
                        upload->failed = true;
                        upload->error = result.error;
                        updateAttachmentBar();
                        return;
                    }
                    upload->sha256 = QString::fromLatin1(result.sha256);
                    startUploadForTask(localId);
                });
        watcher->setFuture(QtConcurrent::run(
            [path]() { return hashFileSha256(path); }));
        return;
    }
    startUploadForTask(localId);
}

void ChatPage::removeUploadTask(const QString &localId)
{
    for (int index = m_uploads.size() - 1; index >= 0; --index) {
        if (m_uploads.at(index).localId == localId) {
            m_uploads.removeAt(index);
        }
    }
}

ChatPage::UploadTask *ChatPage::findUpload(const QString &localId)
{
    for (UploadTask &task : m_uploads) {
        if (task.localId == localId) {
            return &task;
        }
    }
    return nullptr;
}

const ChatPage::UploadTask *ChatPage::findUpload(const QString &localId) const
{
    for (const UploadTask &task : m_uploads) {
        if (task.localId == localId) {
            return &task;
        }
    }
    return nullptr;
}

int ChatPage::uploadingCount(const QString &chatId) const
{
    int count = 0;
    for (const UploadTask &task : m_uploads) {
        if (task.chatId == chatId && !task.ready && !task.failed
            && !task.canceled) {
            ++count;
        }
    }
    return count;
}

int ChatPage::readyAttachmentCount(const QString &chatId) const
{
    int count = 0;
    for (const UploadTask &task : m_uploads) {
        if (task.chatId == chatId && task.ready && task.attachment.isValid()) {
            ++count;
        }
    }
    return count;
}

QVector<Attachment> ChatPage::readyAttachments(const QString &chatId) const
{
    QVector<Attachment> attachments;
    for (const UploadTask &task : m_uploads) {
        if (task.chatId == chatId && task.ready && task.attachment.isValid()) {
            attachments.append(task.attachment);
        }
    }
    return attachments;
}

void ChatPage::clearReadyAttachments(const QString &chatId)
{
    for (int index = m_uploads.size() - 1; index >= 0; --index) {
        const UploadTask &task = m_uploads.at(index);
        if (task.chatId == chatId && task.ready) {
            m_uploads.removeAt(index);
        }
    }
}

void ChatPage::updateAttachmentBar()
{
    if (!m_attachmentBar || !m_attachmentLayout) {
        return;
    }

    while (QLayoutItem *item = m_attachmentLayout->takeAt(0)) {
        if (QWidget *widget = item->widget()) {
            widget->deleteLater();
        }
        delete item;
    }

    int visible = 0;
    for (const UploadTask &task : m_uploads) {
        if (task.chatId != m_currentChatId) {
            continue;
        }
        ++visible;

        auto *row = new QFrame(m_attachmentBar);
        row->setObjectName(QStringLiteral("attachmentCard"));
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(8, 5, 6, 5);
        rowLayout->setSpacing(7);

        auto *iconLabel = new QLabel(row);
        iconLabel->setFixedSize(26, 26);
        Attachment previewAttachment;
        previewAttachment.filename = task.fileName;
        previewAttachment.mime = task.mime;
        previewAttachment.kind = task.mime.startsWith(QStringLiteral("image/"))
            ? QStringLiteral("image")
            : QStringLiteral("file");
        iconLabel->setPixmap(attachmentIcon(previewAttachment).pixmap(24, 24));
        rowLayout->addWidget(iconLabel, 0, Qt::AlignVCenter);

        auto *textLayout = new QVBoxLayout;
        textLayout->setSpacing(1);
        auto *nameLabel = new QLabel(task.fileName, row);
        nameLabel->setTextFormat(Qt::PlainText);
        nameLabel->setWordWrap(false);
        nameLabel->setStyleSheet(QStringLiteral("font-weight: 600;"));
        QFontMetrics metrics(nameLabel->font());
        nameLabel->setText(metrics.elidedText(task.fileName, Qt::ElideMiddle,
                                              280));
        nameLabel->setToolTip(task.fileName);
        textLayout->addWidget(nameLabel);

        QString status;
        if (task.failed) {
            status = QStringLiteral("Ошибка: ") + task.error;
        } else if (task.ready) {
            status = QStringLiteral("Готово | %1").arg(formatByteSize(task.size));
        } else if (task.hashing) {
            status = QStringLiteral("Вычисление SHA-256…");
        } else if (task.inFlight) {
            status = QStringLiteral("Загрузка…");
        } else if (task.queued) {
            status = QStringLiteral("В очереди (не более 3 загрузок)…");
        } else if (!task.uploadId.isEmpty()) {
            status = QStringLiteral("Ожидание загрузки…");
        } else {
            status = QStringLiteral("Подготовка…");
        }
        auto *statusLabel = new QLabel(status, row);
        statusLabel->setTextFormat(Qt::PlainText);
        statusLabel->setStyleSheet(
            task.failed ? QStringLiteral("color: #EF5350; font-size: 10px;")
                        : QStringLiteral("color: palette(text); font-size: 10px;"));
        statusLabel->setWordWrap(true);
        textLayout->addWidget(statusLabel);

        if (!task.failed && !task.ready) {
            auto *progress = new QProgressBar(row);
            progress->setRange(0, 100);
            progress->setValue(
                task.size > 0
                    ? static_cast<int>(qBound<qint64>(
                          qint64(0), task.sentBytes * 100 / task.size,
                          qint64(100)))
                    : 0);
            progress->setTextVisible(true);
            progress->setFixedHeight(14);
            textLayout->addWidget(progress);
        }
        rowLayout->addLayout(textLayout, 1);

        if (task.failed) {
            auto *retryButton = new QToolButton(row);
            retryButton->setText(QStringLiteral("Повторить"));
            rowLayout->addWidget(retryButton, 0, Qt::AlignVCenter);
            connect(retryButton, &QToolButton::clicked, this,
                    [this, localId = task.localId]() { retryUploadTask(localId); });
        }
        auto *removeButton = new QToolButton(row);
        removeButton->setText(task.failed ? QStringLiteral("Убрать")
                                          : QStringLiteral("×"));
        removeButton->setToolTip(
            task.ready ? QStringLiteral("Убрать файл из сообщения")
                       : QStringLiteral("Отменить загрузку и удалить временное состояние"));
        rowLayout->addWidget(removeButton, 0, Qt::AlignVCenter);
        connect(removeButton, &QToolButton::clicked, this,
                [this, localId = task.localId]() { cancelUploadTask(localId); });

        m_attachmentLayout->addWidget(row);
    }

    m_attachmentBar->setVisible(visible > 0);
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
    bool hasSavedChat = false;
    for (const Chat &chat : m_chats) {
        if (chat.type == QStringLiteral("saved")) {
            hasSavedChat = true;
            break;
        }
    }
    if (hasSavedChat) {
        // Saved-чат мог появиться позже списка «Избранного»: переносим
        // сохранённые копии из кэша в ленту.
        mergeSavedItems(m_cache->loadSavedItems());
    }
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

    if (!m_pendingTaskAssigneeId.isEmpty()
        && chat.type == QStringLiteral("direct")
        && (directPeerId(chat).isEmpty()
            || directPeerId(chat) == m_pendingTaskAssigneeId)) {
        const QString assigneeId = m_pendingTaskAssigneeId;
        const QString assigneeName = m_pendingTaskAssigneeName;
        m_pendingTaskAssigneeId.clear();
        m_pendingTaskAssigneeName.clear();
        startTaskDialog(chat.id, QString(), assigneeId, assigneeName);
    }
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

    if (m_newChatDialogPending) {
        m_newChatDialogPending = false;
        if (users.isEmpty()) {
            showStatus(QStringLiteral("Сотрудники не найдены или недоступны."),
                       7000);
        } else {
            // Используем именно свежий ответ /users, а не объединение с кэшем.
            openNewChatDialog(users);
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
        || operation == QStringLiteral("sendMessage")
        || operation == QStringLiteral("startUpload")
        || operation == QStringLiteral("uploadChunk")
        || operation == QStringLiteral("completeUpload")
        || operation == QStringLiteral("cancelUpload")
        || operation == QStringLiteral("downloadFile")
        || operation == QStringLiteral("thumbnail")
        || operation == QStringLiteral("listTasks")
        || operation == QStringLiteral("createTask")
        || operation == QStringLiteral("updateTask")
        || operation == QStringLiteral("changeTaskStatus")
        || operation == QStringLiteral("cancelTask")
        || operation == QStringLiteral("reopenTask")) {
        return;
    }

    if (operation == QStringLiteral("getSupportInfo")) {
        QString pendingId;
        for (auto it = m_rdpIntents.cbegin(); it != m_rdpIntents.cend();
             ++it) {
            pendingId = it.key();
            break;
        }
        const QString name = m_rdpIntents.value(pendingId).userName;
        m_rdpIntents.remove(pendingId);
        QMessageBox::warning(
            this, QStringLiteral("RDP"),
            QStringLiteral("Не удалось получить RDP-данные%1: %2")
                .arg(name.isEmpty() ? QString()
                                    : QStringLiteral(" для ") + name,
                     message));
        return;
    }

    if (operation == QStringLiteral("recordRdpAudit")) {
        QString pendingId;
        for (auto it = m_rdpIntents.cbegin(); it != m_rdpIntents.cend();
             ++it) {
            pendingId = it.key();
            break;
        }
        m_rdpIntents.remove(pendingId);
        if (code == QStringLiteral("RDP_DISABLED")) {
            QMessageBox::information(
                this, QStringLiteral("RDP не разрешён"),
                QStringLiteral("Пользователь не дал согласие на RDP. "
                               "Подключение не запускается."));
        } else if (code == QStringLiteral("RDP_NOT_CONFIGURED")) {
            QMessageBox::information(
                this, QStringLiteral("RDP не настроен"),
                QStringLiteral("Сервер не нашёл rdp_host для пользователя. "
                               "Подключение не запускается."));
        } else {
            QMessageBox::warning(
                this, QStringLiteral("RDP"),
                QStringLiteral("Не удалось записать аудит RDP: ") + message
                    + QStringLiteral("\n\nПодключение не запускается: "
                                     "аудит обязателен."));
        }
        return;
    }

    if (operation == QStringLiteral("listSaved")) {
        m_savedItemsRequested = false;
        showStatus(QStringLiteral("Не удалось загрузить «Избранное»: ")
                       + message,
                   9000);
        return;
    }

    if (operation == QStringLiteral("sync")) {
        m_syncInFlight = false;
        if (code == QStringLiteral("SNAPSHOT_REQUIRED")) {
            recoverFromSnapshotRequired();
            return;
        }
    }

    if (operation == QStringLiteral("getUsers") && m_newChatDialogPending) {
        m_newChatDialogPending = false;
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

void ChatPage::handleUploadStarted(const QString &localId,
                                   const UploadSession &session)
{
    if (!m_active) {
        return;
    }
    UploadTask *task = findUpload(localId);
    if (!task) {
        // Пользователь отменил загрузку, пока сервер создавал сессию:
        // освобождаем резерв, иначе он будет висеть до TTL.
        if (!session.id.isEmpty()) {
            m_api->cancelUpload(localId, session.id);
        }
        return;
    }
    task->uploadId = session.id;
    if (session.chunkSize > 0) {
        task->chunkSize = session.chunkSize;
    }
    task->receivedBytes = qBound<qint64>(0, session.receivedBytes, task->size);
    task->sentBytes = task->receivedBytes;
    task->inFlight = false;
    updateAttachmentBar();
    updateComposerState();
    uploadNextChunk(localId);
}

void ChatPage::handleUploadChunkAccepted(const QString &localId,
                                         const QString &uploadId,
                                         qint64 receivedBytes)
{
    if (!m_active) {
        return;
    }
    UploadTask *task = findUpload(localId);
    if (!task) {
        if (!uploadId.isEmpty()) {
            m_api->cancelUpload(localId, uploadId);
        }
        return;
    }
    task->inFlight = false;
    const qint64 previous = task->sentBytes;
    task->receivedBytes = qBound<qint64>(0, receivedBytes, task->size);
    if (task->receivedBytes <= previous && task->receivedBytes < task->size) {
        task->failed = true;
        task->slotReserved = false;
        task->error = QStringLiteral(
            "Сервер не подтвердил прогресс загрузки. Повторите загрузку.");
        updateAttachmentBar();
        startQueuedUploads();
        return;
    }
    task->sentBytes = task->receivedBytes;
    updateAttachmentBar();
    uploadNextChunk(localId);
}

void ChatPage::handleUploadCompleted(const QString &localId,
                                     const UploadSession &,
                                     const Attachment &attachment)
{
    if (!m_active) {
        return;
    }
    UploadTask *task = findUpload(localId);
    if (!task) {
        return;
    }
    task->inFlight = false;
    task->ready = true;
    task->failed = false;
    task->slotReserved = false;
    task->queued = false;
    task->error.clear();
    task->attachment = attachment;
    task->sentBytes = task->size;
    updateAttachmentBar();
    updateComposerState();
    startQueuedUploads();
    showStatus(QStringLiteral("Файл загружен: «%1»")
                   .arg(attachment.displayName()),
               4000);
}

void ChatPage::handleUploadFailed(const QString &localId,
                                  const QString &,
                                  const QString &message,
                                  const QString &code, bool)
{
    if (!m_active) {
        return;
    }
    UploadTask *task = findUpload(localId);
    if (!task) {
        return;
    }
    task->inFlight = false;
    task->failed = true;
    task->slotReserved = false;
    task->queued = false;
    task->error = message;
    if (code == QStringLiteral("QUOTA_EXCEEDED")
        || code == QStringLiteral("DISK_FULL")
        || code == QStringLiteral("CLEANUP_IN_PROGRESS")
        || code == QStringLiteral("UPLOAD_EXPIRED")) {
        task->uploadId.clear();
        task->sentBytes = 0;
        task->receivedBytes = 0;
    }
    updateAttachmentBar();
    updateComposerState();
    startQueuedUploads();
    showStatus(QStringLiteral("Файл «%1» не загружен: %2")
                   .arg(task->fileName, message),
               10000);
}

void ChatPage::handleUploadCanceled(const QString &localId,
                                    const QString &)
{
    if (!m_active) {
        return;
    }
    UploadTask *task = findUpload(localId);
    if (!task) {
        return;
    }
    task->inFlight = false;
    task->canceled = true;
    task->slotReserved = false;
    removeUploadTask(localId);
    updateAttachmentBar();
    updateComposerState();
    startQueuedUploads();
}

void ChatPage::handleDownloadProgress(const QString &localId,
                                      const QString &,
                                      qint64 receivedBytes, qint64 totalBytes)
{
    if (!m_active) {
        return;
    }
    if (totalBytes <= 0) {
        showStatus(QStringLiteral("Скачивание: %1")
                       .arg(formatByteSize(receivedBytes)),
                   2000);
        return;
    }
    const int percent = static_cast<int>(qBound<qint64>(
        qint64(0), receivedBytes * 100 / totalBytes, qint64(100)));
    if (m_downloadPercents.value(localId, -1) == percent) {
        return;
    }
    m_downloadPercents.insert(localId, percent);
    showStatus(QStringLiteral("Скачивание: %1% (%2 из %3)")
                   .arg(percent)
                   .arg(formatByteSize(receivedBytes),
                        formatByteSize(totalBytes)),
               2000);
}

void ChatPage::handleDownloadFinished(const QString &localId,
                                      const QString &,
                                      const QString &destinationPath)
{
    if (!m_active) {
        return;
    }
    m_downloadPercents.remove(localId);
    showStatus(QStringLiteral("Файл сохранён: %1").arg(destinationPath), 10000);
}

void ChatPage::handleDownloadFailed(const QString &localId,
                                    const QString &,
                                    const QString &message,
                                    const QString &)
{
    if (!m_active) {
        return;
    }
    m_downloadPercents.remove(localId);
    showStatus(QStringLiteral("Не удалось скачать файл: ") + message, 10000);
}

void ChatPage::handleDownloadCanceled(const QString &localId,
                                      const QString &)
{
    if (!m_active) {
        return;
    }
    m_downloadPercents.remove(localId);
    showStatus(QStringLiteral("Скачивание отменено."), 4000);
}

void ChatPage::handleThumbnailFetched(const QString &, const QString &attachmentId,
                                      const QByteArray &data, const QString &mime)
{
    if (!m_active || attachmentId.isEmpty() || data.isEmpty()) {
        return;
    }
    const QString normalizedMime = mime.toLower();
    if (normalizedMime.contains(QStringLiteral("svg"))
        || normalizedMime.contains(QStringLiteral("html"))) {
        return;
    }

    QByteArray format = normalizedMime.mid(normalizedMime.indexOf('/') + 1)
                            .toUtf8();
    if (format == "jpg" || format == "pjpeg") {
        format = "jpeg";
    } else if (format == "x-icon") {
        format = "ico";
    }
    if (format != "png" && format != "jpeg" && format != "webp"
        && format != "gif" && format != "bmp" && format != "ico") {
        return;
    }
    QImageReader reader;
    reader.setFormat(format);
    reader.setAutoTransform(true);
    QBuffer buffer;
    buffer.setData(data);
    buffer.open(QIODevice::ReadOnly);
    reader.setDevice(&buffer);
    const QSize declaredSize = reader.size();
    if (declaredSize.isValid()
        && qint64(declaredSize.width()) * declaredSize.height()
            > 4096LL * 4096LL) {
        return;
    }
    const QImage image = reader.read();
    if (image.isNull()) {
        return;
    }
    if (qint64(image.width()) * image.height() > 4096LL * 4096LL) {
        return;
    }
    m_thumbnails.insert(attachmentId, QPixmap::fromImage(image));
    if (!m_currentChatId.isEmpty()) {
        renderMessages(false, true);
    }
}

void ChatPage::handleThumbnailFailed(const QString &, const QString &attachmentId,
                                     const QString &)
{
    if (!m_active) {
        return;
    }
    // Иконка остаётся; повторно превью не запрашиваем.
    m_thumbnailRequests.insert(attachmentId);
}

void ChatPage::handleSavedItemsReceived(const QVector<SavedItem> &items,
                                        bool hasMore,
                                        const QString &nextCursor,
                                        const QString &retentionNotice)
{
    if (!m_active) {
        return;
    }
    m_savedItemsRequested = true;
    if (!retentionNotice.trimmed().isEmpty()) {
        m_retentionNotice = retentionNotice.trimmed();
    }
    mergeSavedItems(items);
    updateSavedNotice();

    if (hasMore && !nextCursor.isEmpty()) {
        m_api->listSaved(100, nextCursor);
    }

    const Chat *savedChat = nullptr;
    for (const Chat &chat : m_chats) {
        if (chat.type == QStringLiteral("saved")) {
            savedChat = &chat;
            break;
        }
    }
    if (savedChat && m_currentChatId == savedChat->id) {
        renderMessages(false, true);
    }
}

void ChatPage::handleMessageSaved(const QString &,
                                  const QVector<SavedItem> &items)
{
    if (!m_active) {
        return;
    }
    mergeSavedItems(items);
    const Chat *savedChat = nullptr;
    for (const Chat &chat : m_chats) {
        if (chat.type == QStringLiteral("saved")) {
            savedChat = &chat;
            break;
        }
    }
    if (savedChat) {
        if (!items.isEmpty()) {
            m_savedItemsRequested = true;
        }
        if (m_currentChatId == savedChat->id) {
            renderMessages(false, true);
        }
    }
    showStatus(items.isEmpty()
                   ? QStringLiteral("Сохранено в «Избранное».")
                   : QStringLiteral("Сохранено в «Избранное»: %1.")
                         .arg(items.size()),
               5000);
}

void ChatPage::handleFileSaved(const QString &, const SavedItem &item)
{
    if (!m_active) {
        return;
    }
    mergeSavedItems(QVector<SavedItem>{item});
    showStatus(QStringLiteral("Файл сохранён в «Избранное»."), 5000);
}

void ChatPage::handleSavedRemoved(const QString &savedId)
{
    if (!m_active || savedId.isEmpty()) {
        return;
    }

    QSet<QString> removedMessageIds;
    for (auto it = m_savedIdByMessage.cbegin();
         it != m_savedIdByMessage.cend();) {
        if (it.value() == savedId) {
            removedMessageIds.insert(it.key());
            it = m_savedIdByMessage.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_savedIdByAttachment.cbegin();
         it != m_savedIdByAttachment.cend();) {
        if (it.value() == savedId) {
            it = m_savedIdByAttachment.erase(it);
        } else {
            ++it;
        }
    }
    m_cache->removeSavedItem(savedId);

    // Убираем только копию в saved-чате: исходное сообщение в обычном чате
    // не затрагивается.
    for (const Chat &chat : m_chats) {
        if (chat.type != QStringLiteral("saved")) {
            continue;
        }
        QVector<Message> &messages = m_messages[chat.id];
        for (int index = messages.size() - 1; index >= 0; --index) {
            const Message &message = messages.at(index);
            if (removedMessageIds.contains(message.id) && !message.id.isEmpty()) {
                m_cache->removeMessage(message.id);
                messages.removeAt(index);
            }
        }
    }

    if (!m_currentChatId.isEmpty()) {
        renderMessages(false, true);
    }
    updateChatList();
    showStatus(QStringLiteral("Удалено из «Избранного»."), 4000);
}

void ChatPage::ensureSavedItemsRequested()
{
    if (m_savedItemsRequested || !m_active) {
        return;
    }
    m_savedItemsRequested = true;
    m_api->listSaved(100);
}

void ChatPage::mergeSavedItems(const QVector<SavedItem> &items)
{
    QString savedChatId;
    for (const Chat &chat : m_chats) {
        if (chat.type == QStringLiteral("saved")) {
            savedChatId = chat.id;
            break;
        }
    }

    QVector<SavedItem> persisted;
    for (const SavedItem &item : items) {
        if (!item.isValid()) {
            continue;
        }
        persisted.append(item);
        if (!item.messageId.isEmpty()) {
            m_savedIdByMessage.insert(item.messageId, item.id);
        }
        if (!item.attachmentId.isEmpty()) {
            m_savedIdByAttachment.insert(item.attachmentId, item.id);
        }

        if (savedChatId.isEmpty()) {
            continue;
        }

        if (item.hasMessage && !item.message.id.isEmpty()) {
            // Отдельная копия для saved-чата: id исходного сообщения
            // остаётся в своём чате и не перезаписывается в кэше.
            Message message = item.message;
            const QString originalId = message.id;
            message.id = QStringLiteral("saved:%1").arg(item.id);
            message.seq = 0;
            message.chatId = savedChatId;
            message.clientMsgId.clear();
            message.attachments = item.message.attachments;
            if (item.hasAttachment && item.attachment.isValid()) {
                bool present = false;
                for (const Attachment &attachment : message.attachments) {
                    if (attachment.id == item.attachment.id) {
                        present = true;
                        break;
                    }
                }
                if (!present) {
                    message.attachments.append(item.attachment);
                }
            }
            message.attachmentCount = message.attachments.size();
            upsertMessage(message);
            m_cache->saveMessage(message);
            m_savedIdByMessage.insert(message.id, item.id);
            m_savedIdByMessage.insert(originalId, item.id);
            if (!item.messageId.isEmpty()) {
                m_savedIdByMessage.insert(item.messageId, item.id);
            }
        } else if (item.hasAttachment && item.attachment.isValid()) {
            Message message;
            message.id = QStringLiteral("saved-item:%1").arg(item.id);
            message.chatId = savedChatId;
            message.senderId = m_currentUserId;
            message.type = QStringLiteral("file");
            message.createdAtMs = item.createdAtMs;
            message.attachments = {item.attachment};
            message.attachmentCount = 1;
            upsertMessage(message);
            m_cache->saveMessage(message);
            m_savedIdByMessage.insert(message.id, item.id);
        }
    }
    if (!persisted.isEmpty()) {
        m_cache->saveSavedItems(persisted);
    }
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
    } else if (event.type == QStringLiteral("history.pruned")) {
        applyHistoryPruned(event.data);
    } else if (event.type == QStringLiteral("file.deleted")
               || event.type == QStringLiteral("attachment.deleted")) {
        applyAttachmentDeleted(event.data);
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
    } else if (event.type == QStringLiteral("task.created")) {
        applyTaskCreated(event.data, event.seq);
    } else if (event.type == QStringLiteral("task.updated")) {
        applyTaskUpdated(event.data);
    } else if (event.type == QStringLiteral("task.status_changed")) {
        applyTaskStatusChanged(event.data, event.seq);
    } else if (event.type == QStringLiteral("task.cancelled")) {
        applyTaskCancelled(event.data, event.seq);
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

void ChatPage::applyHistoryPruned(const QJsonObject &data)
{
    const QString chatId = data.value(QStringLiteral("chat_id")).toString();
    if (chatId.isEmpty()) {
        return;
    }

    // Кэш чистим всегда, даже если чат не открыт и его лента не загружена
    // в m_messages.
    QSet<QString> removedIds;
    const QStringList cachedRemoved =
        m_cache->pruneMessages(chatId, kHistoryKeepMessages);
    for (const QString &messageId : cachedRemoved) {
        removedIds.insert(messageId);
    }

    // В загруженной ленте оставляем kHistoryKeepMessages последних
    // подтверждённых сообщений. Локальные записи (seq <= 0) — это очередь
    // отправки или карточки «Избранного», серверная история их не касается.
    QVector<Message> *messages = nullptr;
    auto messagesIt = m_messages.find(chatId);
    if (messagesIt != m_messages.end()) {
        messages = &messagesIt.value();
        QVector<int> confirmed;
        confirmed.reserve(messages->size());
        for (int index = 0; index < messages->size(); ++index) {
            if (messages->at(index).seq > 0) {
                confirmed.append(index);
            }
        }
        if (confirmed.size() > kHistoryKeepMessages) {
            std::sort(confirmed.begin(), confirmed.end(),
                      [messages](int left, int right) {
                          const Message &leftMessage = messages->at(left);
                          const Message &rightMessage = messages->at(right);
                          if (leftMessage.seq != rightMessage.seq) {
                              return leftMessage.seq > rightMessage.seq;
                          }
                          if (leftMessage.createdAtMs
                              != rightMessage.createdAtMs) {
                              return leftMessage.createdAtMs
                                  > rightMessage.createdAtMs;
                          }
                          return leftMessage.id > rightMessage.id;
                      });
            QSet<int> keep;
            for (int index = 0; index < kHistoryKeepMessages; ++index) {
                keep.insert(confirmed.at(index));
            }
            QVector<Message> pruned;
            pruned.reserve(messages->size()
                           - (confirmed.size() - kHistoryKeepMessages));
            for (int index = 0; index < messages->size(); ++index) {
                if (keep.contains(index)) {
                    pruned.append(messages->at(index));
                } else {
                    removedIds.insert(messages->at(index).id);
                }
            }
            *messages = pruned;
        }
    }

    // Если preview указывал на удалённое сообщение, показываем последнее
    // оставшееся (из ленты или из кэша для неоткрытого чата).
    Chat *chat = findChat(chatId);
    if (chat && chat->hasLastMessage
        && removedIds.contains(chat->lastMessage.id)) {
        Message replacement;
        bool hasReplacement = false;
        if (messages) {
            for (const Message &message : *messages) {
                if (message.seq <= 0) {
                    continue;
                }
                if (!hasReplacement || message.seq > replacement.seq
                    || (message.seq == replacement.seq
                        && message.createdAtMs >= replacement.createdAtMs)) {
                    replacement = message;
                    hasReplacement = true;
                }
            }
        }
        if (!hasReplacement) {
            const QVector<Message> latest = m_cache->loadMessages(chatId, 1);
            if (!latest.isEmpty()) {
                replacement = latest.last();
                hasReplacement = true;
            }
        }
        if (hasReplacement) {
            chat->lastMessage = replacement;
            chat->hasLastMessage = true;
            chat->lastMessageAtMs = replacement.createdAtMs;
        } else {
            chat->lastMessage = Message();
            chat->hasLastMessage = false;
            chat->lastMessageAtMs = 0;
        }
        m_cache->saveChat(*chat);
    }

    // Старше сохранённых 10 сообщений сервер уже ничего не отдаст.
    m_hasMoreBefore[chatId] = false;

    updateChatList();
    if (chatId == m_currentChatId) {
        renderMessages(false, true);
    }
}

void ChatPage::applyAttachmentDeleted(const QJsonObject &data)
{
    const QString attachmentId =
        data.value(QStringLiteral("attachment_id")).toString();
    if (attachmentId.isEmpty()) {
        return;
    }
    const qint64 deletedAt = parseIsoTimestamp(
        data.value(QStringLiteral("deleted_at")).toString());
    const QString reason =
        data.value(QStringLiteral("reason")).toString();
    const qint64 stamp = deletedAt > 0 ? deletedAt
                                       : QDateTime::currentMSecsSinceEpoch();

    bool changedCurrent = false;
    for (auto chatIt = m_messages.begin(); chatIt != m_messages.end();
         ++chatIt) {
        for (Message &message : chatIt.value()) {
            bool changed = false;
            for (Attachment &attachment : message.attachments) {
                if (attachment.id == attachmentId) {
                    attachment.deletedAtMs = stamp;
                    if (!reason.isEmpty()) {
                        attachment.deletedReason = reason;
                    }
                    changed = true;
                }
            }
            if (changed) {
                m_cache->saveMessage(message);
                if (chatIt.key() == m_currentChatId) {
                    changedCurrent = true;
                }
            }
        }
    }

    if (changedCurrent) {
        renderMessages(false, true);
    }
    updateChatList();
    showStatus(QStringLiteral(
                   "Файл удалён автоочисткой или администратором."),
               7000);
}

void ChatPage::applyTaskCreated(const QJsonObject &data, qint64 seq)
{
    Task task = Task::fromJson(data.value(QStringLiteral("task")).toObject());
    Message message =
        Message::fromJson(data.value(QStringLiteral("message")).toObject());
    if (!task.isValid() && message.hasTask) {
        task = message.task;
    }
    if (!task.isValid()) {
        return;
    }
    mergeTask(task);
    emit taskChanged(task);

    if (message.isValid()) {
        message.task = task;
        message.hasTask = true;
        message.taskId = task.id;
        if (message.type.isEmpty()) {
            message.type = QStringLiteral("task");
        }
        if (message.chatId.isEmpty()) {
            message.chatId = task.chatId;
        }
        Chat *chat = findChat(message.chatId);
        if (!chat) {
            Chat placeholder;
            placeholder.id = message.chatId;
            m_chats.append(placeholder);
            chat = findChat(message.chatId);
            requestChats();
        }
        upsertMessage(message);
        m_cache->saveMessage(message);
        if (chat) {
            if (!chat->hasLastMessage
                || message.seq >= chat->lastMessage.seq) {
                chat->lastMessage = message;
                chat->hasLastMessage = true;
                chat->lastMessageAtMs = message.createdAtMs;
            }
            const bool own = !message.senderId.isEmpty()
                && message.senderId == m_currentUserId;
            if (!own) {
                if (isChatVisible(message.chatId)) {
                    const qint64 lastSeq = latestSeq(message.chatId);
                    if (lastSeq > 0) {
                        markReadLocally(message.chatId, lastSeq);
                        scheduleMarkRead(message.chatId, lastSeq);
                    }
                } else {
                    ++chat->unreadCount;
                }
            }
            m_cache->saveChat(*chat);
        }
        if (message.chatId == m_currentChatId) {
            renderMessages(true);
        }
    }
    updateTaskCardMessages(task);
    updateChatList();
    scheduleTaskBadgeRefresh();

    const QString key = QStringLiteral("task.created:%1:%2")
                            .arg(task.id)
                            .arg(seq > 0 ? QString::number(seq)
                                         : QString::number(task.createdAtMs));
    if (task.assigneeId == m_currentUserId
        && task.creatorId != m_currentUserId) {
        QString text = task.title;
        text += QStringLiteral("\n") + TaskRules::dueSummary(task)
            + QStringLiteral(" | от ") + userDisplayName(task.creatorId);
        notifyTask(key, QStringLiteral("Вам выдано задание"), text,
                   task.priority == QStringLiteral("urgent"));
    } else if (task.creatorId == m_currentUserId) {
        notifyTask(key, QStringLiteral("Задание выдано"),
                   task.title + QStringLiteral("\nИсполнитель: ")
                       + userDisplayName(task.assigneeId),
                   false);
    }
}

void ChatPage::applyTaskUpdated(const QJsonObject &data)
{
    const Task task =
        Task::fromJson(data.value(QStringLiteral("task")).toObject());
    if (!task.isValid()) {
        return;
    }
    mergeTask(task);
    updateTaskCardMessages(task);
    scheduleTaskBadgeRefresh();
    emit taskChanged(task);
}

void ChatPage::applyTaskStatusChanged(const QJsonObject &data, qint64 seq)
{
    const QString taskId = data.value(QStringLiteral("task_id")).toString();
    const QString chatId = data.value(QStringLiteral("chat_id")).toString();
    const QString status = data.value(QStringLiteral("status")).toString();
    const QString previous =
        data.value(QStringLiteral("previous_status")).toString();
    const QString actorId =
        data.value(QStringLiteral("actor_id")).toString();
    const qint64 at = parseIsoTimestamp(
        data.value(QStringLiteral("at")).toString());
    if (taskId.isEmpty() || status.isEmpty()) {
        return;
    }

    Task task = m_tasks.value(taskId);
    if (task.isValid()) {
        task.status = status;
        task.updatedAtMs = at > 0 ? at : QDateTime::currentMSecsSinceEpoch();
        if (status == QStringLiteral("done") && task.completedAtMs == 0) {
            task.completedAtMs = task.updatedAtMs;
        }
        if (status != QStringLiteral("done")) {
            task.completedAtMs = 0;
        }
        mergeTask(task);
        emit taskChanged(task);
    }

    bool changedCurrent = false;
    QVector<Message> &messages = m_messages[chatId];
    for (Message &message : messages) {
        if (message.type != QStringLiteral("task")
            || (message.taskId != taskId
                && !(message.hasTask && message.task.id == taskId))) {
            continue;
        }
        if (!message.hasTask) {
            message.task = task;
            if (message.task.id.isEmpty()) {
                message.task.id = taskId;
            }
            if (message.task.chatId.isEmpty()) {
                message.task.chatId = chatId;
            }
            message.hasTask = true;
            message.taskId = taskId;
        }
        message.task.status = status;
        message.task.updatedAtMs = at > 0 ? at
                                          : QDateTime::currentMSecsSinceEpoch();
        if (status == QStringLiteral("done")) {
            message.task.completedAtMs = message.task.updatedAtMs;
        } else if (status != QStringLiteral("done")) {
            message.task.completedAtMs = 0;
        }
        m_cache->saveMessage(message);
        if (chatId == m_currentChatId) {
            changedCurrent = true;
        }
    }
    Chat *chat = findChat(chatId);
    if (chat && chat->hasLastMessage
        && (chat->lastMessage.taskId == taskId
            || (chat->lastMessage.hasTask
                && chat->lastMessage.task.id == taskId))) {
        chat->lastMessage.task.status = status;
        m_cache->saveChat(*chat);
    }
    if (changedCurrent) {
        renderMessages(false);
    }
    updateChatList();
    scheduleTaskBadgeRefresh();

    if (!m_currentUserId.isEmpty() && actorId == m_currentUserId) {
        return;
    }
    if (task.isValid()
        && (task.assigneeId == m_currentUserId
            || task.creatorId == m_currentUserId)) {
        QString title = QStringLiteral("Статус задания изменён");
        if (status == QStringLiteral("done")) {
            title = QStringLiteral("Задание выполнено");
        }
        QString text = task.title;
        if (text.isEmpty()) {
            text = QStringLiteral("Задание");
        }
        text += QStringLiteral(": ") + TaskRules::statusLabel(status);
        if (!previous.isEmpty() && previous != status) {
            text += QStringLiteral(" (было: ")
                + TaskRules::statusLabel(previous) + QLatin1Char(')');
        }
        notifyTask(QStringLiteral("task.status_changed:%1:%2:%3")
                       .arg(taskId, status)
                       .arg(seq > 0 ? QString::number(seq)
                                    : QString::number(at)),
                   title, text, false);
    }
}

void ChatPage::applyTaskCancelled(const QJsonObject &data, qint64 seq)
{
    const QString taskId = data.value(QStringLiteral("task_id")).toString();
    const QString chatId = data.value(QStringLiteral("chat_id")).toString();
    const QString actorId =
        data.value(QStringLiteral("actor_id")).toString();
    const QString reason = data.value(QStringLiteral("reason")).toString();
    const qint64 at = parseIsoTimestamp(
        data.value(QStringLiteral("at")).toString());
    if (taskId.isEmpty()) {
        return;
    }
    const qint64 stamp = at > 0 ? at : QDateTime::currentMSecsSinceEpoch();

    Task task = m_tasks.value(taskId);
    if (task.isValid()) {
        task.status = QStringLiteral("cancelled");
        task.cancelledAtMs = stamp;
        task.updatedAtMs = stamp;
        mergeTask(task);
        emit taskChanged(task);
    }

    bool changedCurrent = false;
    QVector<Message> &messages = m_messages[chatId];
    for (Message &message : messages) {
        if (message.type != QStringLiteral("task")
            || (message.taskId != taskId
                && !(message.hasTask && message.task.id == taskId))) {
            continue;
        }
        if (!message.hasTask) {
            message.task = task;
            if (message.task.id.isEmpty()) {
                message.task.id = taskId;
            }
            if (message.task.chatId.isEmpty()) {
                message.task.chatId = chatId;
            }
            message.hasTask = true;
            message.taskId = taskId;
        }
        message.task.status = QStringLiteral("cancelled");
        message.task.cancelledAtMs = stamp;
        message.task.updatedAtMs = stamp;
        m_cache->saveMessage(message);
        if (chatId == m_currentChatId) {
            changedCurrent = true;
        }
    }
    Chat *chat = findChat(chatId);
    if (chat && chat->hasLastMessage
        && (chat->lastMessage.taskId == taskId
            || (chat->lastMessage.hasTask
                && chat->lastMessage.task.id == taskId))) {
        chat->lastMessage.task.status = QStringLiteral("cancelled");
        m_cache->saveChat(*chat);
    }
    if (changedCurrent) {
        renderMessages(false);
    }
    updateChatList();
    scheduleTaskBadgeRefresh();

    if (!m_currentUserId.isEmpty() && actorId == m_currentUserId) {
        return;
    }
    if (task.isValid()
        && (task.assigneeId == m_currentUserId
            || task.creatorId == m_currentUserId)) {
        QString text = task.title.isEmpty() ? QStringLiteral("Задание")
                                            : task.title;
        if (!reason.isEmpty()) {
            text += QStringLiteral("\nПричина: ") + reason;
        }
        notifyTask(QStringLiteral("task.cancelled:%1:%2")
                       .arg(taskId)
                       .arg(seq > 0 ? QString::number(seq)
                                    : QString::number(stamp)),
                   QStringLiteral("Задание отменено"), text, false);
    }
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
        return QStringLiteral("Пересылка, не архив");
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
            QString preview = pending->text.simplified();
            if (preview.isEmpty() && !pending->attachments.isEmpty()) {
                preview = QStringLiteral("[файл] ")
                    + pending->attachments.first().displayName();
                if (pending->attachments.size() > 1) {
                    preview += QStringLiteral(" +%1")
                                   .arg(pending->attachments.size() - 1);
                }
            }
            QString text = QStringLiteral("Вы: ") + preview;
            if (pending->permanentFailure) {
                text += QStringLiteral(" | не отправлено");
            } else {
                text += QStringLiteral(" | отправка…");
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
    if (message.type == QStringLiteral("task")) {
        const Task task = taskForMessage(message);
        if (task.isValid()) {
            QString preview = QStringLiteral("Задание: ") + task.title;
            preview += QStringLiteral(" | ")
                + TaskRules::statusLabel(task.status);
            if (maxLength > 0 && preview.size() > maxLength) {
                preview = preview.left(maxLength - 1) + QStringLiteral("…");
            }
            return preview;
        }
        return QStringLiteral("Задание");
    }
    QString text = message.text.simplified();
    if (!message.attachments.isEmpty()) {
        if (!text.isEmpty()) {
            text += QLatin1Char(' ');
        }
        const Attachment &first = message.attachments.first();
        text += QStringLiteral("[файл] ") + first.displayName();
        if (message.attachments.size() > 1) {
            text += QStringLiteral(" +%1").arg(message.attachments.size() - 1);
        }
    } else if (message.attachmentCount > 0) {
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
