#include "taskspage.h"

#include "apiclient.h"
#include "taskutils.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDate>
#include <QDateTime>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTabBar>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>

namespace {

enum TaskListRole {
    TaskIdRole = Qt::UserRole + 1,
    TitleRole,
    AssigneeRole,
    MetaRole,
    PriorityRole,
    StatusRole,
    OverdueRole,
};

class TaskListDelegate : public QStyledItemDelegate
{
public:
    explicit TaskListDelegate(QObject *parent = nullptr)
        : QStyledItemDelegate(parent)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return QSize(320, 80);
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

        const QColor primary = selected
            ? palette.color(QPalette::HighlightedText)
            : palette.color(QPalette::Text);
        QColor secondary = selected
            ? palette.color(QPalette::HighlightedText)
            : palette.color(QPalette::Mid);
        if (selected) {
            secondary.setAlpha(195);
        }

        const QString priority = index.data(PriorityRole).toString();
        const QRect accent(card.left() + 1, card.top() + 8, 4,
                           card.height() - 16);
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(TaskRules::priorityColor(priority)));
        painter->drawRoundedRect(accent, 2, 2);

        QRect content = card.adjusted(14, 6, -10, -6);

        QFont titleFont = option.font;
        titleFont.setBold(true);
        const QFontMetrics titleMetrics(titleFont);
        painter->setFont(titleFont);
        painter->setPen(primary);
        const QString title = index.data(TitleRole).toString();
        int titleWidth = content.width();
        if (index.data(OverdueRole).toBool()) {
            const QString badge = QStringLiteral("Просрочено");
            QFont badgeFont = option.font;
            badgeFont.setPointSizeF(qMax(7.0, option.font.pointSizeF() - 1.0));
            badgeFont.setBold(true);
            const QFontMetrics badgeMetrics(badgeFont);
            const int badgeWidth = badgeMetrics.horizontalAdvance(badge) + 12;
            const QRect badgeRect(content.right() - badgeWidth, content.top(),
                                  badgeWidth, 18);
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(0xB3261E));
            painter->drawRoundedRect(badgeRect, 8, 8);
            painter->setFont(badgeFont);
            painter->setPen(Qt::white);
            painter->drawText(badgeRect, Qt::AlignCenter, badge);
            titleWidth -= badgeWidth + 8;
        }
        painter->setFont(titleFont);
        painter->setPen(primary);
        painter->drawText(
            QRect(content.left(), content.top(), qMax(20, titleWidth), 20),
            Qt::AlignLeft | Qt::AlignVCenter,
            titleMetrics.elidedText(title, Qt::ElideRight,
                                    qMax(20, titleWidth)));

        QFont metaFont = option.font;
        metaFont.setPointSizeF(qMax(7.5, option.font.pointSizeF() - 0.8));
        const QFontMetrics metaMetrics(metaFont);
        painter->setFont(metaFont);
        painter->setPen(secondary);
        painter->drawText(
            QRect(content.left(), content.top() + 24, content.width(), 17),
            Qt::AlignLeft | Qt::AlignVCenter,
            metaMetrics.elidedText(index.data(AssigneeRole).toString(),
                                   Qt::ElideRight, content.width()));
        painter->drawText(
            QRect(content.left(), content.top() + 44, content.width(), 17),
            Qt::AlignLeft | Qt::AlignVCenter,
            metaMetrics.elidedText(index.data(MetaRole).toString(),
                                   Qt::ElideRight, content.width()));

        painter->restore();
    }
};

} // namespace

TasksPage::TasksPage(ApiClient *api, QWidget *parent)
    : QWidget(parent)
    , m_api(api)
{
    Q_ASSERT(m_api);

    m_refreshTimer = new QTimer(this);
    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(350);
    connect(m_refreshTimer, &QTimer::timeout, this, [this]() {
        m_dirty = false;
        refresh();
    });

    setupUi();

    connect(m_api, &ApiClient::tasksReceived, this,
            &TasksPage::handleTasksReceived);
    connect(m_api, &ApiClient::taskCreated, this,
            [this](const QString &, const Task &task, const Message &, qint64) {
                applyTaskUpdate(task);
            });
    connect(m_api, &ApiClient::taskUpdated, this, &TasksPage::applyTaskUpdate);
    connect(m_api, &ApiClient::taskStatusChanged, this,
            &TasksPage::applyTaskUpdate);
    connect(m_api, &ApiClient::taskCancelled, this, &TasksPage::applyTaskUpdate);
    connect(m_api, &ApiClient::taskReopened, this, &TasksPage::applyTaskUpdate);
    connect(m_api, &ApiClient::requestFailedDetailed, this,
            &TasksPage::handleRequestFailed);
    connect(m_api, &ApiClient::usersReceived, this,
            &TasksPage::handleUsersReceived);
}

void TasksPage::setupUi()
{
    setObjectName(QStringLiteral("tasksPage"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(14, 12, 14, 10);
    root->setSpacing(7);

    auto *header = new QHBoxLayout;
    auto *backButton = new QPushButton(QStringLiteral("← К чатам"), this);
    backButton->setObjectName(QStringLiteral("tasksBackButton"));
    backButton->setToolTip(QStringLiteral("Вернуться к списку чатов"));
    connect(backButton, &QPushButton::clicked, this,
            &TasksPage::backRequested);
    header->addWidget(backButton);

    m_heading = new QLabel(QStringLiteral("Задания"), this);
    m_heading->setStyleSheet(
        QStringLiteral("font-size: 18px; font-weight: 600;"));
    header->addWidget(m_heading);
    header->addStretch(1);
    m_refreshButton = new QPushButton(QStringLiteral("Обновить"), this);
    connect(m_refreshButton, &QPushButton::clicked, this,
            &TasksPage::refresh);
    header->addWidget(m_refreshButton);
    root->addLayout(header);

    m_tabs = new QTabBar(this);
    m_tabs->setExpanding(false);
    m_tabs->setDrawBase(false);
    connect(m_tabs, &QTabBar::currentChanged, this, &TasksPage::selectTab);
    root->addWidget(m_tabs);

    auto *filters = new QHBoxLayout;
    filters->setSpacing(8);
    auto *filterLabel = new QLabel(QStringLiteral("Фильтры:"), this);
    filterLabel->setStyleSheet(QStringLiteral("color: palette(text);"));
    filters->addWidget(filterLabel);

    m_statusFilter = new QComboBox(this);
    m_statusFilter->addItem(QStringLiteral("Все статусы"), QString());
    m_statusFilter->addItem(QStringLiteral("Новые"), QStringLiteral("new"));
    m_statusFilter->addItem(QStringLiteral("В работе"),
                            QStringLiteral("in_progress"));
    m_statusFilter->addItem(QStringLiteral("Выполненные"),
                            QStringLiteral("done"));
    m_statusFilter->addItem(QStringLiteral("Отменённые"),
                            QStringLiteral("cancelled"));
    filters->addWidget(m_statusFilter);

    m_priorityFilter = new QComboBox(this);
    m_priorityFilter->addItem(QStringLiteral("Все приоритеты"), QString());
    m_priorityFilter->addItem(QStringLiteral("Обычные"),
                              QStringLiteral("normal"));
    m_priorityFilter->addItem(QStringLiteral("К сроку"),
                              QStringLiteral("deadline"));
    m_priorityFilter->addItem(QStringLiteral("Срочные"),
                              QStringLiteral("urgent"));
    filters->addWidget(m_priorityFilter);

    m_overdueFilter = new QCheckBox(QStringLiteral("Только просроченные"), this);
    filters->addWidget(m_overdueFilter);
    filters->addStretch(1);
    root->addLayout(filters);

    auto *statusRow = new QHBoxLayout;
    m_statusLabel = new QLabel(this);
    m_statusLabel->setStyleSheet(
        QStringLiteral("color: palette(text); font-size: 10px;"));
    statusRow->addWidget(m_statusLabel);
    statusRow->addStretch(1);
    m_errorLabel = new QLabel(this);
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setStyleSheet(QStringLiteral("color: #EF5350;"));
    m_errorLabel->hide();
    statusRow->addWidget(m_errorLabel, 1);
    root->addLayout(statusRow);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(createListPanel());
    splitter->addWidget(createDetailPanel());
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({360, 720});
    root->addWidget(splitter, 1);

    connect(m_statusFilter, &QComboBox::currentIndexChanged, this, [this]() {
        if (m_active) {
            requestTasks(false);
        }
    });
    connect(m_priorityFilter, &QComboBox::currentIndexChanged, this, [this]() {
        if (m_active) {
            requestTasks(false);
        }
    });
    connect(m_overdueFilter, &QCheckBox::toggled, this, [this]() {
        if (m_active) {
            requestTasks(false);
        }
    });
}

QWidget *TasksPage::createListPanel()
{
    auto *panel = new QWidget(this);
    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 6, 0);
    layout->setSpacing(5);

    m_list = new QListWidget(panel);
    m_list->setObjectName(QStringLiteral("taskList"));
    m_list->setItemDelegate(new TaskListDelegate(m_list));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setMouseTracking(true);
    m_list->setAlternatingRowColors(false);
    m_list->setStyleSheet(
        QStringLiteral("QListWidget#taskList { border: none; outline: none; }"));
    layout->addWidget(m_list, 1);

    m_loadMoreButton = new QPushButton(QStringLiteral("Показать ещё"), panel);
    m_loadMoreButton->hide();
    layout->addWidget(m_loadMoreButton);

    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        const QListWidgetItem *item = m_list->item(row);
        if (!item) {
            return;
        }
        selectTask(item->data(TaskIdRole).toString());
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *item) {
                if (!item) {
                    return;
                }
                const Task task = m_tasksById.value(item->data(TaskIdRole).toString());
                if (task.isValid()) {
                    updateDetails();
                }
            });
    connect(m_loadMoreButton, &QPushButton::clicked, this,
            [this]() { requestTasks(true); });
    return panel;
}

QWidget *TasksPage::createDetailPanel()
{
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto *content = new QWidget(scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(14, 4, 14, 8);
    layout->setSpacing(8);

    m_detailTitle = new QLabel(content);
    m_detailTitle->setWordWrap(true);
    m_detailTitle->setTextFormat(Qt::PlainText);
    m_detailTitle->setStyleSheet(
        QStringLiteral("font-size: 17px; font-weight: 600;"));
    layout->addWidget(m_detailTitle);

    auto *badgeRow = new QHBoxLayout;
    m_detailPriority = new QLabel(content);
    m_detailPriority->setTextFormat(Qt::PlainText);
    m_detailPriority->setStyleSheet(
        QStringLiteral("border-radius: 4px; padding: 3px 8px;"));
    badgeRow->addWidget(m_detailPriority);
    m_detailOverdue = new QLabel(QStringLiteral("Просрочено"), content);
    m_detailOverdue->setStyleSheet(
        QStringLiteral("color: white; background: #B3261E; "
                       "border-radius: 4px; padding: 3px 8px; "
                       "font-weight: 600;"));
    m_detailOverdue->hide();
    badgeRow->addWidget(m_detailOverdue);
    badgeRow->addStretch(1);
    layout->addLayout(badgeRow);

    m_detailDescription = new QLabel(content);
    m_detailDescription->setWordWrap(true);
    m_detailDescription->setTextFormat(Qt::PlainText);
    m_detailDescription->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_detailDescription);

    m_detailInfo = new QLabel(content);
    m_detailInfo->setWordWrap(true);
    m_detailInfo->setTextFormat(Qt::PlainText);
    m_detailInfo->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_detailInfo);

    auto *actionRow = new QHBoxLayout;
    actionRow->setSpacing(6);
    m_takeButton = new QPushButton(QStringLiteral("Взять в работу"), content);
    m_doneButton = new QPushButton(QStringLiteral("Выполнить"), content);
    m_cancelButton = new QPushButton(QStringLiteral("Отменить"), content);
    m_reopenButton = new QPushButton(QStringLiteral("Переоткрыть"), content);
    m_openChatButton = new QPushButton(QStringLiteral("Открыть в чате"), content);
    actionRow->addWidget(m_takeButton);
    actionRow->addWidget(m_doneButton);
    actionRow->addWidget(m_cancelButton);
    actionRow->addWidget(m_reopenButton);
    actionRow->addWidget(m_openChatButton);
    actionRow->addStretch(1);
    layout->addLayout(actionRow);

    m_detailHint = new QLabel(content);
    m_detailHint->setWordWrap(true);
    m_detailHint->setStyleSheet(
        QStringLiteral("color: palette(text); font-size: 10px;"));
    layout->addWidget(m_detailHint);

    auto *historyTitle = new QLabel(QStringLiteral("История"), content);
    historyTitle->setStyleSheet(QStringLiteral("font-weight: 600;"));
    layout->addWidget(historyTitle);
    m_history = new QTextEdit(content);
    m_history->setReadOnly(true);
    m_history->setMinimumHeight(110);
    m_history->setMaximumHeight(180);
    layout->addWidget(m_history);
    layout->addStretch(1);

    scroll->setWidget(content);

    connect(m_takeButton, &QPushButton::clicked, this, [this]() {
        const Task task = selectedTask();
        if (!task.isValid()) {
            return;
        }
        setBusy(true);
        showError(QString());
        emit statusMessage(QStringLiteral("Берём задание в работу…"), 3000);
        m_api->changeTaskStatus(task.id, QStringLiteral("in_progress"));
    });
    connect(m_doneButton, &QPushButton::clicked, this, [this]() {
        const Task task = selectedTask();
        if (!task.isValid()) {
            return;
        }
        setBusy(true);
        showError(QString());
        emit statusMessage(QStringLiteral("Отмечаем задание выполненным…"), 3000);
        m_api->changeTaskStatus(task.id, QStringLiteral("done"));
    });
    connect(m_cancelButton, &QPushButton::clicked, this, [this]() {
        const Task task = selectedTask();
        if (!task.isValid()) {
            return;
        }
        if (QMessageBox::question(
                this, QStringLiteral("Отменить задание"),
                QStringLiteral("Отменить задание «%1»? Карточка в чате "
                               "останется, но задание станет отменённым.")
                    .arg(task.title))
            != QMessageBox::Yes) {
            return;
        }
        setBusy(true);
        showError(QString());
        emit statusMessage(QStringLiteral("Отмена задания…"), 3000);
        m_api->cancelTask(task.id);
    });
    connect(m_reopenButton, &QPushButton::clicked, this, [this]() {
        const Task task = selectedTask();
        if (!task.isValid()) {
            return;
        }
        setBusy(true);
        showError(QString());
        emit statusMessage(QStringLiteral("Переоткрытие задания…"), 3000);
        m_api->reopenTask(task.id);
    });
    connect(m_openChatButton, &QPushButton::clicked, this, [this]() {
        const Task task = selectedTask();
        if (task.chatId.isEmpty()) {
            return;
        }
        emit openChatRequested(task.chatId);
    });

    return scroll;
}

void TasksPage::start(const QJsonObject &user)
{
    m_active = true;
    m_loading = false;
    m_appendRequest = false;
    m_dirty = false;
    m_nextCursor.clear();
    m_selectedTaskId.clear();
    m_tasksById.clear();
    m_orderedTaskIds.clear();
    m_users.clear();

    m_currentUserId = user.value(QStringLiteral("id")).toString();
    if (m_currentUserId.isEmpty()) {
        m_currentUserId = user.value(QStringLiteral("user_id")).toString();
    }
    m_currentDisplayName =
        user.value(QStringLiteral("full_name")).toString().trimmed();
    if (m_currentDisplayName.isEmpty()) {
        m_currentDisplayName = user.value(QStringLiteral("username")).toString();
    }
    m_currentRole = user.value(QStringLiteral("role")).toString();

    rebuildTabs();
    m_statusLabel->clear();
    m_errorLabel->hide();
    m_list->clear();
    m_detailTitle->setText(QStringLiteral("Выберите задание"));
    m_detailDescription->clear();
    m_detailInfo->clear();
    m_detailPriority->hide();
    m_detailOverdue->hide();
    m_history->clear();
    updateActions();
    m_api->getUsers(QString(), 100);
    requestTasks(false);
}

void TasksPage::stop()
{
    m_active = false;
    m_loading = false;
    m_dirty = false;
    m_refreshTimer->stop();
    m_tasksById.clear();
    m_orderedTaskIds.clear();
    m_users.clear();
    m_tabRoles.clear();
    m_selectedTaskId.clear();
    m_nextCursor.clear();
    m_currentUserId.clear();
    m_currentDisplayName.clear();
    m_currentRole.clear();
    const QSignalBlocker blocker(m_tabs);
    while (m_tabs->count() > 0) {
        m_tabs->removeTab(0);
    }
    if (m_list) {
        const QSignalBlocker listBlocker(m_list);
        m_list->clear();
    }
    if (m_loadMoreButton) {
        m_loadMoreButton->hide();
    }
    if (m_statusLabel) {
        m_statusLabel->clear();
    }
    if (m_errorLabel) {
        m_errorLabel->hide();
    }
    if (m_detailTitle) {
        m_detailTitle->setText(QStringLiteral("Выберите задание"));
    }
    if (m_detailDescription) {
        m_detailDescription->clear();
    }
    if (m_detailInfo) {
        m_detailInfo->clear();
    }
    if (m_history) {
        m_history->clear();
    }
    if (m_detailPriority) {
        m_detailPriority->hide();
    }
    if (m_detailOverdue) {
        m_detailOverdue->hide();
    }
}

bool TasksPage::isActive() const
{
    return m_active;
}

void TasksPage::updateCurrentUser(const QJsonObject &user)
{
    if (!m_active) {
        return;
    }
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
    if (!role.isEmpty() && role != m_currentRole) {
        m_currentRole = role;
        rebuildTabs();
        requestTasks(false);
    }
    updateDetails();
}

void TasksPage::refresh()
{
    if (!m_active) {
        return;
    }
    requestTasks(false);
}

void TasksPage::rebuildTabs()
{
    const QString current = currentRole();
    const QSignalBlocker blocker(m_tabs);
    while (m_tabs->count() > 0) {
        m_tabs->removeTab(0);
    }
    m_tabRoles.clear();

    m_tabRoles.append(QStringLiteral("assignee"));
    m_tabs->addTab(QStringLiteral("Мои"));
    if (m_currentRole == QStringLiteral("manager")
        || m_currentRole == QStringLiteral("admin")) {
        m_tabRoles.append(QStringLiteral("creator"));
        m_tabs->addTab(QStringLiteral("Выданные мной"));
    }
    if (m_currentRole == QStringLiteral("admin")) {
        m_tabRoles.append(QStringLiteral("all"));
        m_tabs->addTab(QStringLiteral("Все"));
    }

    int target = m_tabRoles.indexOf(current);
    if (target < 0) {
        target = 0;
    }
    m_tabs->setCurrentIndex(target);
}

QString TasksPage::currentRole() const
{
    if (!m_tabs || m_tabRoles.isEmpty()) {
        return QStringLiteral("assignee");
    }
    const int index = m_tabs->currentIndex();
    if (index < 0 || index >= m_tabRoles.size()) {
        return QStringLiteral("assignee");
    }
    return m_tabRoles.at(index);
}

TasksPage::ListFilter TasksPage::currentFilter() const
{
    ListFilter filter;
    filter.status = m_statusFilter->currentData().toString();
    filter.priority = m_priorityFilter->currentData().toString();
    filter.overdueOnly = m_overdueFilter->isChecked();
    return filter;
}

void TasksPage::selectTab(int index)
{
    if (!m_active || index < 0 || index >= m_tabRoles.size()) {
        return;
    }
    m_selectedTaskId.clear();
    requestTasks(false);
}

void TasksPage::requestTasks(bool append)
{
    if (!m_active) {
        return;
    }
    const QString role = currentRole();
    if (append && m_nextCursor.isEmpty()) {
        return;
    }
    const ListFilter filter = currentFilter();
    m_loading = true;
    m_appendRequest = append;
    m_requestedRole = role;
    m_errorLabel->hide();
    if (!append) {
        m_nextCursor.clear();
        m_statusLabel->setText(QStringLiteral("Загрузка заданий…"));
    }
    m_refreshButton->setEnabled(false);
    if (m_loadMoreButton) {
        m_loadMoreButton->setEnabled(false);
    }
    m_api->listTasks(role, filter.status, filter.priority,
                     filter.overdueOnly, append ? m_nextCursor : QString(), 50);
}

void TasksPage::handleTasksReceived(const QString &role,
                                    const QVector<Task> &tasks, bool hasMore,
                                    const QString &nextCursor)
{
    if (!m_active || role != currentRole() || role != m_requestedRole) {
        return;
    }

    m_loading = false;
    m_refreshButton->setEnabled(true);
    m_errorLabel->hide();

    const Task focused = m_tasksById.value(m_selectedTaskId);
    if (!m_appendRequest) {
        m_tasksById.clear();
        m_orderedTaskIds.clear();
    }
    for (const Task &task : tasks) {
        if (!task.isValid()) {
            continue;
        }
        if (!m_tasksById.contains(task.id)) {
            m_orderedTaskIds.append(task.id);
        }
        m_tasksById.insert(task.id, task);
    }
    if (focused.isValid() && !m_tasksById.contains(focused.id)) {
        m_tasksById.insert(focused.id, focused);
    }
    m_nextCursor = nextCursor;
    m_appendRequest = false;

    m_loadMoreButton->setVisible(hasMore && !nextCursor.isEmpty());
    m_loadMoreButton->setEnabled(true);
    m_statusLabel->setText(
        QStringLiteral("Заданий: %1").arg(m_orderedTaskIds.size()));

    populateList();

    if (currentRole() == QStringLiteral("assignee")
        && m_statusFilter->currentData().toString().isEmpty()
        && m_priorityFilter->currentData().toString().isEmpty()
        && !m_overdueFilter->isChecked()) {
        int active = 0;
        for (const QString &id : m_orderedTaskIds) {
            const Task task = m_tasksById.value(id);
            if (task.status == QStringLiteral("new")
                || task.status == QStringLiteral("in_progress")) {
                ++active;
            }
        }
        emit activeTaskCountChanged(active);
    }
}

void TasksPage::handleUsersReceived(const QVector<UserSummary> &users, bool)
{
    if (!m_active) {
        return;
    }
    for (const UserSummary &user : users) {
        if (user.isValid()) {
            m_users.insert(user.id, user);
        }
    }
    populateList();
    updateDetails();
}

void TasksPage::populateList()
{
    if (!m_list) {
        return;
    }
    const QString selected = m_selectedTaskId;
    {
        const QSignalBlocker blocker(m_list);
        m_list->clear();
        for (const QString &id : m_orderedTaskIds) {
            const Task task = m_tasksById.value(id);
            if (!task.isValid()) {
                continue;
            }
            auto *item = new QListWidgetItem(m_list);
            updateItem(item, task);
        }
        if (!selected.isEmpty()) {
            for (int row = 0; row < m_list->count(); ++row) {
                if (m_list->item(row)->data(TaskIdRole).toString() == selected) {
                    m_list->setCurrentRow(row);
                    break;
                }
            }
        } else if (m_list->count() > 0) {
            m_list->setCurrentRow(0);
            m_selectedTaskId = m_list->item(0)->data(TaskIdRole).toString();
        }
    }
    updateDetails();
}

void TasksPage::updateItem(QListWidgetItem *item, const Task &task)
{
    if (!item) {
        return;
    }
    item->setData(TaskIdRole, task.id);
    item->setData(TitleRole, task.title);
    item->setData(AssigneeRole,
                  QStringLiteral("Исполнитель: ") + userName(task.assigneeId));
    item->setData(MetaRole,
                  TaskRules::dueSummary(task) + QStringLiteral(" | ")
                      + TaskRules::statusLabel(task.status));
    item->setData(PriorityRole, task.priority);
    item->setData(StatusRole, task.status);
    item->setData(OverdueRole, TaskRules::isTaskOverdue(task));
    item->setToolTip(
        QStringLiteral("%1\n%2\n%3")
            .arg(task.title, TaskRules::dueSummary(task),
                 TaskRules::statusLabel(task.status)));
}

void TasksPage::updateDetails()
{
    const Task task = selectedTask();
    const bool hasTask = task.isValid();

    m_takeButton->setVisible(hasTask);
    m_doneButton->setVisible(hasTask);
    m_cancelButton->setVisible(hasTask);
    m_reopenButton->setVisible(hasTask);
    m_openChatButton->setVisible(hasTask && !task.chatId.isEmpty());

    if (!hasTask) {
        m_detailTitle->setText(QStringLiteral("Выберите задание"));
        m_detailDescription->setText(
            QStringLiteral("Список загружается из API. Локального кэша "
                           "заданий нет: при ошибке будет показано сообщение."));
        m_detailInfo->clear();
        m_detailPriority->hide();
        m_detailOverdue->hide();
        m_history->clear();
        m_detailHint->setText(
            QStringLiteral("Вкладки «Выданные мной» и «Все» доступны "
                           "руководителю и администратору."));
        updateActions();
        return;
    }

    m_detailTitle->setText(task.title);
    m_detailPriority->setText(TaskRules::priorityLabel(task.priority));
    m_detailPriority->setStyleSheet(
        QStringLiteral("background: %1; color: %2; border-radius: 4px; "
                       "padding: 3px 8px; font-weight: 600;")
            .arg(TaskRules::priorityColor(task.priority),
                 TaskRules::priorityTextColor(task.priority)));
    m_detailPriority->show();
    m_detailOverdue->setVisible(TaskRules::isTaskOverdue(task));

    m_detailDescription->setText(
        task.description.trimmed().isEmpty()
            ? QStringLiteral("Без описания.")
            : task.description);

    QStringList info;
    info.append(QStringLiteral("Исполнитель: ") + userName(task.assigneeId));
    info.append(QStringLiteral("Создатель: ") + userName(task.creatorId));
    info.append(QStringLiteral("Срок: ")
                + (task.priority == QStringLiteral("deadline")
                       ? TaskRules::dueDateLabel(task.dueDate)
                       : (task.priority == QStringLiteral("urgent")
                              ? QStringLiteral("Срочно, без даты")
                              : QStringLiteral("без срока"))));
    info.append(QStringLiteral("Статус: ") + TaskRules::statusLabel(task.status));
    info.append(QStringLiteral("Создано: ")
                + TaskRules::formatTaskDateTime(task.createdAtMs));
    if (task.updatedAtMs > 0) {
        info.append(QStringLiteral("Обновлено: ")
                    + TaskRules::formatTaskDateTime(task.updatedAtMs));
    }
    if (task.completedAtMs > 0) {
        info.append(QStringLiteral("Выполнено: ")
                    + TaskRules::formatTaskDateTime(task.completedAtMs));
    }
    if (task.cancelledAtMs > 0) {
        info.append(QStringLiteral("Отменено: ")
                    + TaskRules::formatTaskDateTime(task.cancelledAtMs));
    }
    if (!task.attachments.isEmpty()) {
        info.append(QStringLiteral("Файлы задания (не защищены от автоочистки):"));
        for (const Attachment &attachment : task.attachments) {
            info.append(QStringLiteral("- %1 | %2")
                            .arg(attachment.displayName(),
                                 formatByteSize(attachment.size)));
        }
    }
    m_detailInfo->setText(info.join(QLatin1Char('\n')));

    QStringList history;
    for (const TaskEvent &event : task.events) {
        QString line = TaskRules::formatTaskDateTime(event.createdAtMs)
            + QStringLiteral(" | ") + TaskRules::eventTypeLabel(event.type);
        if (!event.actorId.isEmpty()) {
            line += QStringLiteral(" | ") + userName(event.actorId);
        }
        history.append(line);
    }
    m_history->setPlainText(history.isEmpty()
                                ? QStringLiteral("История пока недоступна.")
                                : history.join(QLatin1Char('\n')));

    updateActions();
    if (!canChangeStatus(task) && !canCancel(task) && !canReopen(task)) {
        m_detailHint->setText(
            QStringLiteral("Управление заданием доступно исполнителю, "
                           "создателю (manager/admin) или администратору."));
    } else {
        m_detailHint->setText(
            QStringLiteral("Все изменения фиксируются сервером в истории "
                           "задания."));
    }
}

void TasksPage::updateActions()
{
    const Task task = selectedTask();
    const bool valid = task.isValid();
    const bool statusAllowed = valid && canChangeStatus(task);
    m_takeButton->setVisible(valid && statusAllowed
                             && task.status == QStringLiteral("new"));
    m_doneButton->setVisible(valid && statusAllowed
                             && (task.status == QStringLiteral("new")
                                 || task.status
                                     == QStringLiteral("in_progress")));
    m_cancelButton->setVisible(valid && !task.isTerminal()
                               && canCancel(task));
    m_reopenButton->setVisible(valid
                               && task.status == QStringLiteral("done")
                               && canReopen(task));
    m_openChatButton->setVisible(valid && !task.chatId.isEmpty());
}

void TasksPage::selectTask(const QString &taskId)
{
    if (taskId.isEmpty()) {
        return;
    }
    m_selectedTaskId = taskId;
    updateDetails();
}

Task TasksPage::selectedTask() const
{
    return m_tasksById.value(m_selectedTaskId);
}

QString TasksPage::userName(const QString &userId) const
{
    if (userId.isEmpty()) {
        return QStringLiteral("—");
    }
    if (userId == m_currentUserId) {
        return m_currentDisplayName.isEmpty()
            ? QStringLiteral("Вы")
            : m_currentDisplayName + QStringLiteral(" (вы)");
    }
    const auto it = m_users.constFind(userId);
    if (it != m_users.cend() && it->isValid()) {
        return it->displayName();
    }
    return userId.left(8);
}

bool TasksPage::canChangeStatus(const Task &task) const
{
    if (!task.isValid()) {
        return false;
    }
    if (m_currentRole == QStringLiteral("admin")) {
        return true;
    }
    if (task.assigneeId == m_currentUserId) {
        return true;
    }
    return m_currentRole == QStringLiteral("manager")
        && task.creatorId == m_currentUserId;
}

bool TasksPage::canCancel(const Task &task) const
{
    if (!task.isValid()) {
        return false;
    }
    if (m_currentRole == QStringLiteral("admin")) {
        return true;
    }
    return task.creatorId == m_currentUserId;
}

bool TasksPage::canReopen(const Task &task) const
{
    return canCancel(task);
}

void TasksPage::applyTaskUpdate(const Task &task)
{
    if (!m_active || !task.isValid()) {
        return;
    }
    const bool known = m_tasksById.contains(task.id);
    m_tasksById.insert(task.id, task);
    if (known) {
        for (int row = 0; row < m_list->count(); ++row) {
            QListWidgetItem *item = m_list->item(row);
            if (item->data(TaskIdRole).toString() == task.id) {
                updateItem(item, task);
                break;
            }
        }
    }
    if (m_selectedTaskId == task.id) {
        updateDetails();
    } else if (!known) {
        scheduleRefresh();
    }
    setBusy(false);
    m_dirty = true;
}

void TasksPage::openTask(const Task &task)
{
    if (!task.isValid()) {
        return;
    }
    m_tasksById.insert(task.id, task);
    m_selectedTaskId = task.id;
    bool found = false;
    for (int row = 0; row < m_list->count(); ++row) {
        if (m_list->item(row)->data(TaskIdRole).toString() == task.id) {
            const QSignalBlocker blocker(m_list);
            m_list->setCurrentRow(row);
            found = true;
            break;
        }
    }
    if (!found) {
        const QSignalBlocker blocker(m_list);
        m_list->clearSelection();
    }
    updateDetails();
    m_dirty = true;
}

void TasksPage::handleRequestFailed(const QString &operation,
                                    const QString &message, const QString &code,
                                    int httpStatus)
{
    if (!m_active) {
        return;
    }
    const bool listOperation = operation == QStringLiteral("listTasks");
    const bool actionOperation =
        operation == QStringLiteral("changeTaskStatus")
        || operation == QStringLiteral("cancelTask")
        || operation == QStringLiteral("reopenTask")
        || operation == QStringLiteral("updateTask");
    if (!listOperation && !actionOperation) {
        return;
    }

    if (listOperation) {
        m_loading = false;
        m_appendRequest = false;
        m_refreshButton->setEnabled(true);
        if (m_loadMoreButton) {
            m_loadMoreButton->setEnabled(true);
        }
        m_statusLabel->clear();
        showError(QStringLiteral("Не удалось загрузить задания: ") + message);
    } else {
        setBusy(false);
        showError(QStringLiteral("Не удалось изменить задание: ") + message);
    }
    if (code == QStringLiteral("FORBIDDEN") || httpStatus == 403) {
        showError(QStringLiteral("Недостаточно прав: ") + message);
    }
    emit statusMessage(message, httpStatus >= 500 ? 6000 : 8000);
}

void TasksPage::scheduleRefresh()
{
    m_dirty = true;
    if (!m_active) {
        return;
    }
    if (isVisible()) {
        m_refreshTimer->start();
    }
}

void TasksPage::setBusy(bool busy)
{
    if (m_refreshButton) {
        m_refreshButton->setEnabled(!busy);
    }
    m_takeButton->setEnabled(!busy);
    m_doneButton->setEnabled(!busy);
    m_cancelButton->setEnabled(!busy);
    m_reopenButton->setEnabled(!busy);
    m_openChatButton->setEnabled(!busy);
}

void TasksPage::showError(const QString &message)
{
    if (message.isEmpty()) {
        m_errorLabel->hide();
        return;
    }
    m_errorLabel->setText(message);
    m_errorLabel->show();
}

void TasksPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!m_active) {
        return;
    }
    if (m_dirty || m_orderedTaskIds.isEmpty()) {
        m_dirty = false;
        refresh();
    }
}
