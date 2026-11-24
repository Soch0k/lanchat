#include "taskspage.h"

#include "apiclient.h"
#include "format.h"
#include "taskutils.h"

#include <QAbstractItemView>
#include <QBrush>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStringList>
#include <QTabBar>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

namespace {
const int kTaskIdRole = Qt::UserRole;
const int kTaskIdColumn = 0;
}

TasksPage::TasksPage(ApiClient *api, QWidget *parent)
    : QWidget(parent)
    , m_api(api)
    , m_userId()
    , m_userRole()
    , m_selectedTaskId()
    , m_pendingOpenTaskId()
    , m_loading(false)
    , m_hasMore(false)
    , m_active(false)
    , m_appendRequest(false)
    , m_refreshAfterResponse(false)
    , m_tabs(nullptr)
    , m_statusFilter(nullptr)
    , m_priorityFilter(nullptr)
    , m_overdueFilter(nullptr)
    , m_refreshButton(nullptr)
    , m_loadMoreButton(nullptr)
    , m_list(nullptr)
    , m_errorLabel(nullptr)
    , m_detailTitle(nullptr)
    , m_detailMeta(nullptr)
    , m_detailDescription(nullptr)
    , m_history(nullptr)
    , m_takeButton(nullptr)
    , m_doneButton(nullptr)
    , m_cancelButton(nullptr)
    , m_reopenButton(nullptr)
    , m_openChatButton(nullptr)
{
    setObjectName(QStringLiteral("tasksPage"));
    setupUi();

    connect(m_api, &ApiClient::tasksReceived, this,
            [this](const QString &role, const QJsonArray &tasks, bool hasMore,
                   const QString &nextCursor) {
        handleTasksReceived(role, tasks, hasMore, nextCursor);
    });
    connect(m_api, &ApiClient::tasksFailed, this, &TasksPage::handleTasksFailed);
    connect(m_api, &ApiClient::taskFetched, this, &TasksPage::handleTaskFetched);
    connect(m_api, &ApiClient::taskActionFailed, this,
            &TasksPage::handleTaskActionFailed);
    connect(m_api, &ApiClient::taskCreated, this,
            [this](const QString &, const QJsonObject &task, const QJsonObject &, qint64) {
        if (!m_active || task.value(QStringLiteral("id")).toString().isEmpty())
            return;
        const QString role = currentRole();
        const bool matches = role == QLatin1String("all")
                || (role == QLatin1String("assignee")
                    && task.value(QStringLiteral("assignee_id")).toString() == m_userId)
                || (role == QLatin1String("creator")
                    && task.value(QStringLiteral("creator_id")).toString() == m_userId);
        if (!matches)
            return;
        const QString id = task.value(QStringLiteral("id")).toString();
        if (!m_tasksById.contains(id))
            m_order.prepend(id);
        m_tasksById.insert(id, task);
        populate();
    });
    connect(m_api, &ApiClient::taskUpdated, this, [this](const QJsonObject &task) {
        const QString id = task.value(QStringLiteral("id")).toString();
        if (!id.isEmpty() && m_tasksById.contains(id)) {
            m_tasksById.insert(id, task);
            populate();
        }
    });
    connect(m_api, &ApiClient::taskStatusChanged, this, [this](const QJsonObject &task) {
        const QString id = task.value(QStringLiteral("id")).toString();
        if (!id.isEmpty() && m_tasksById.contains(id)) {
            m_tasksById.insert(id, task);
            populate();
        }
    });
    connect(m_api, &ApiClient::taskCancelled, this, [this](const QJsonObject &task) {
        const QString id = task.value(QStringLiteral("id")).toString();
        if (!id.isEmpty() && m_tasksById.contains(id)) {
            m_tasksById.insert(id, task);
            populate();
        }
    });
    connect(m_api, &ApiClient::taskReopened, this, [this](const QJsonObject &task) {
        const QString id = task.value(QStringLiteral("id")).toString();
        if (!id.isEmpty() && m_tasksById.contains(id)) {
            m_tasksById.insert(id, task);
            populate();
        }
    });

    updateDetails();
    updateActions();
}

void TasksPage::setupUi()
{
    setStyleSheet(QStringLiteral(
        "QWidget#tasksPage { background: #ffffff; }"
        "QFrame#tasksHeader { background: #1f3b57; }"
        "QLabel#tasksTitle { color: #ffffff; font-size: 15pt; font-weight: 600; }"
        "QLabel#tasksSubtitle { color: #b7cee2; }"
        "QPushButton { border: 1px solid #b9c6d3; border-radius: 4px;"
        "  padding: 4px 10px; background: #ffffff; color: #22313f; }"
        "QPushButton:hover { background: #eef4fa; }"
        "QPushButton:disabled { color: #9aa8b5; background: #f2f4f6; }"
        "QPushButton#tasksBack { color: #ffffff; background: #2f557c;"
        "  border: 1px solid #547ba2; }"
        "QTabBar::tab { padding: 6px 14px; border: 1px solid #c9d4df;"
        "  border-bottom: none; background: #eef3f8; color: #33475a; }"
        "QTabBar::tab:selected { background: #ffffff; color: #1f3b57;"
        "  font-weight: 600; }"
        "QTreeWidget#taskTree { border: 1px solid #d9e1e9; background: #ffffff; }"
        "QTreeWidget#taskTree::item { padding: 3px; }"
        "QTreeWidget#taskTree::item:selected { background: #d7e7f5; color: #14283c; }"
        "QFrame#taskDetails { background: #f7f9fb; border-left: 1px solid #d9e1e9; }"
        "QLabel#taskDetailTitle { color: #1f3b57; font-size: 12pt; font-weight: 600; }"
        "QLabel#taskDetailMeta { color: #40576c; }"
        "QTextEdit#taskDetailDescription { background: #ffffff; color: #22313f;"
        "  border: 1px solid #d9e1e9; }"
        "QTextEdit#taskHistory { background: #ffffff; border: 1px solid #d9e1e9; }"
        "QLabel#taskError { color: #b00020; }"));

    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    QFrame *header = new QFrame(this);
    header->setObjectName(QStringLiteral("tasksHeader"));
    QHBoxLayout *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(14, 9, 14, 9);
    headerLayout->setSpacing(10);
    QPushButton *back = new QPushButton(QStringLiteral("← К чатам"), header);
    back->setObjectName(QStringLiteral("tasksBack"));
    headerLayout->addWidget(back);
    QVBoxLayout *titles = new QVBoxLayout;
    titles->setSpacing(1);
    QLabel *title = new QLabel(QStringLiteral("Задания"), header);
    title->setObjectName(QStringLiteral("tasksTitle"));
    QLabel *subtitle = new QLabel(
                QStringLiteral("Исполнитель определяется контекстом и не "
                               "редактируется в форме."), header);
    subtitle->setObjectName(QStringLiteral("tasksSubtitle"));
    titles->addWidget(title);
    titles->addWidget(subtitle);
    headerLayout->addLayout(titles, 1);
    layout->addWidget(header);
    connect(back, &QPushButton::clicked, this, &TasksPage::backRequested);

    QWidget *body = new QWidget(this);
    QVBoxLayout *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(12, 10, 12, 10);
    bodyLayout->setSpacing(7);

    QHBoxLayout *filterRow = new QHBoxLayout;
    filterRow->setSpacing(8);
    m_tabs = new QTabBar(body);
    m_tabs->setExpanding(false);
    filterRow->addWidget(m_tabs);
    filterRow->addSpacing(8);
    QLabel *statusLabel = new QLabel(QStringLiteral("Статус:"), body);
    m_statusFilter = new QComboBox(body);
    m_statusFilter->addItem(QStringLiteral("Все"), QString());
    m_statusFilter->addItem(QStringLiteral("Новые"), QStringLiteral("new"));
    m_statusFilter->addItem(QStringLiteral("В работе"), QStringLiteral("in_progress"));
    m_statusFilter->addItem(QStringLiteral("Выполненные"), QStringLiteral("done"));
    m_statusFilter->addItem(QStringLiteral("Отменённые"), QStringLiteral("cancelled"));
    QLabel *priorityLabel = new QLabel(QStringLiteral("Приоритет:"), body);
    m_priorityFilter = new QComboBox(body);
    m_priorityFilter->addItem(QStringLiteral("Все"), QString());
    m_priorityFilter->addItem(QStringLiteral("Обычные"), QStringLiteral("normal"));
    m_priorityFilter->addItem(QStringLiteral("К сроку"), QStringLiteral("deadline"));
    m_priorityFilter->addItem(QStringLiteral("Срочные"), QStringLiteral("urgent"));
    m_overdueFilter = new QCheckBox(QStringLiteral("Только просроченные"), body);
    m_refreshButton = new QPushButton(QStringLiteral("Обновить"), body);
    filterRow->addWidget(statusLabel);
    filterRow->addWidget(m_statusFilter);
    filterRow->addWidget(priorityLabel);
    filterRow->addWidget(m_priorityFilter);
    filterRow->addWidget(m_overdueFilter);
    filterRow->addStretch(1);
    filterRow->addWidget(m_refreshButton);
    bodyLayout->addLayout(filterRow);

    m_errorLabel = new QLabel(body);
    m_errorLabel->setObjectName(QStringLiteral("taskError"));
    m_errorLabel->setTextFormat(Qt::PlainText);
    m_errorLabel->setWordWrap(true);
    m_errorLabel->hide();
    bodyLayout->addWidget(m_errorLabel);

    QSplitter *splitter = new QSplitter(Qt::Horizontal, body);
    splitter->setChildrenCollapsible(false);

    QWidget *listPanel = new QWidget(splitter);
    QVBoxLayout *listLayout = new QVBoxLayout(listPanel);
    listLayout->setContentsMargins(0, 0, 0, 0);
    listLayout->setSpacing(5);
    m_list = new QTreeWidget(listPanel);
    m_list->setObjectName(QStringLiteral("taskTree"));
    m_list->setColumnCount(5);
    m_list->setHeaderLabels(QStringList()
                            << QStringLiteral("Приоритет")
                            << QStringLiteral("Заголовок")
                            << QStringLiteral("Исполнитель")
                            << QStringLiteral("Срок")
                            << QStringLiteral("Статус"));
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_list->setAllColumnsShowFocus(true);
    m_list->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    listLayout->addWidget(m_list, 1);
    m_loadMoreButton = new QPushButton(
                QStringLiteral("Загрузить ещё"), listPanel);
    m_loadMoreButton->hide();
    listLayout->addWidget(m_loadMoreButton, 0, Qt::AlignRight);
    splitter->addWidget(listPanel);

    QFrame *details = new QFrame(splitter);
    details->setObjectName(QStringLiteral("taskDetails"));
    QVBoxLayout *detailsLayout = new QVBoxLayout(details);
    detailsLayout->setContentsMargins(12, 12, 12, 12);
    detailsLayout->setSpacing(7);
    m_detailTitle = new QLabel(QStringLiteral("Выберите задание"), details);
    m_detailTitle->setObjectName(QStringLiteral("taskDetailTitle"));
    m_detailTitle->setTextFormat(Qt::PlainText);
    m_detailTitle->setWordWrap(true);
    detailsLayout->addWidget(m_detailTitle);
    m_detailMeta = new QLabel(details);
    m_detailMeta->setObjectName(QStringLiteral("taskDetailMeta"));
    m_detailMeta->setWordWrap(true);
    m_detailMeta->setTextFormat(Qt::PlainText);
    detailsLayout->addWidget(m_detailMeta);
    m_detailDescription = new QTextEdit(details);
    m_detailDescription->setObjectName(QStringLiteral("taskDetailDescription"));
    m_detailDescription->setReadOnly(true);
    m_detailDescription->setMaximumHeight(110);
    detailsLayout->addWidget(m_detailDescription);
    QLabel *historyTitle = new QLabel(QStringLiteral("История"), details);
    historyTitle->setStyleSheet(QStringLiteral("font-weight: 600; color: #33475a;"));
    detailsLayout->addWidget(historyTitle);
    m_history = new QTextEdit(details);
    m_history->setObjectName(QStringLiteral("taskHistory"));
    m_history->setReadOnly(true);
    detailsLayout->addWidget(m_history, 1);

    QHBoxLayout *actions = new QHBoxLayout;
    actions->setSpacing(5);
    m_takeButton = new QPushButton(QStringLiteral("Взять в работу"), details);
    m_doneButton = new QPushButton(QStringLiteral("Выполнить"), details);
    m_cancelButton = new QPushButton(QStringLiteral("Отменить"), details);
    m_reopenButton = new QPushButton(QStringLiteral("Переоткрыть"), details);
    actions->addWidget(m_takeButton);
    actions->addWidget(m_doneButton);
    actions->addWidget(m_cancelButton);
    actions->addWidget(m_reopenButton);
    detailsLayout->addLayout(actions);
    m_openChatButton = new QPushButton(QStringLiteral("Открыть чат"), details);
    detailsLayout->addWidget(m_openChatButton, 0, Qt::AlignLeft);
    splitter->addWidget(details);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    splitter->setSizes(QList<int>() << 620 << 340);
    bodyLayout->addWidget(splitter, 1);

    layout->addWidget(body, 1);

    connect(m_tabs, &QTabBar::currentChanged, this, &TasksPage::selectTab);
    connect(m_statusFilter, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) { if (m_active) requestTasks(false); });
    connect(m_priorityFilter, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) { if (m_active) requestTasks(false); });
    connect(m_overdueFilter, &QCheckBox::toggled, this,
            [this](bool) { if (m_active) requestTasks(false); });
    connect(m_refreshButton, &QPushButton::clicked, this, &TasksPage::refresh);
    connect(m_loadMoreButton, &QPushButton::clicked, this,
            [this]() { requestTasks(true); });
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, [this]() {
        QTreeWidgetItem *item = m_list->currentItem();
        m_selectedTaskId = item
                ? item->data(kTaskIdColumn, kTaskIdRole).toString() : QString();
        updateDetails();
        updateActions();
    });
    connect(m_list, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem *, int) {
        if (m_openChatButton->isEnabled())
            m_openChatButton->click();
    });
    connect(m_takeButton, &QPushButton::clicked, this,
            [this]() { changeStatus(QStringLiteral("in_progress")); });
    connect(m_doneButton, &QPushButton::clicked, this,
            [this]() { changeStatus(QStringLiteral("done")); });
    connect(m_cancelButton, &QPushButton::clicked, this, &TasksPage::cancelTask);
    connect(m_reopenButton, &QPushButton::clicked, this, &TasksPage::reopenTask);
    connect(m_openChatButton, &QPushButton::clicked, this, [this]() {
        const QJsonObject task = selectedTask();
        const QString chatId = task.value(QStringLiteral("chat_id")).toString();
        if (!chatId.isEmpty())
            emit openChatRequested(chatId);
    });
}

void TasksPage::start(const QJsonObject &user)
{
    m_user = user;
    m_userId = user.value(QStringLiteral("id")).toString();
    m_userRole = user.value(QStringLiteral("role")).toString();
    m_active = true;
    m_refreshAfterResponse = false;
    m_selectedTaskId.clear();
    m_pendingOpenTaskId.clear();
    m_tasksById.clear();
    m_order.clear();
    rebuildTabs();
    m_errorLabel->hide();
    requestTasks(false);
}

void TasksPage::stop()
{
    m_active = false;
    m_appendRequest = false;
    m_refreshAfterResponse = false;
    m_user = QJsonObject();
    m_userId.clear();
    m_userRole.clear();
    m_users.clear();
    m_tasksById.clear();
    m_order.clear();
    m_selectedTaskId.clear();
    m_pendingOpenTaskId.clear();
    m_list->clear();
    m_hasMore = false;
    m_nextCursor.clear();
    m_loading = false;
    m_loadMoreButton->hide();
    m_errorLabel->hide();
    updateDetails();
    updateActions();
}

void TasksPage::refresh()
{
    if (!m_active)
        return;
    requestTasks(false);
}

void TasksPage::setUsers(const QJsonArray &users)
{
    for (const QJsonValue &value : users) {
        const QJsonObject user = value.toObject();
        const QString id = user.value(QStringLiteral("id")).toString();
        if (!id.isEmpty())
            m_users.insert(id, user);
    }
    populate();
    updateDetails();
}

void TasksPage::openTask(const QString &taskId)
{
    if (taskId.isEmpty())
        return;
    m_pendingOpenTaskId = taskId;
    if (m_tasksById.contains(taskId)) {
        selectTask(taskId);
        return;
    }
    emit statusMessage(QStringLiteral("Загрузка задания…"), 3000);
    m_api->getTask(taskId);
}

void TasksPage::rebuildTabs()
{
    const QString previousRole = currentRole();
    const QSignalBlocker blocker(m_tabs);
    while (m_tabs->count() > 0)
        m_tabs->removeTab(0);

    m_tabs->addTab(QStringLiteral("Мои"));
    m_tabs->setTabData(0, QStringLiteral("assignee"));
    if (m_userRole == QLatin1String("manager") || m_userRole == QLatin1String("admin")) {
        m_tabs->addTab(QStringLiteral("Выданные мной"));
        m_tabs->setTabData(m_tabs->count() - 1, QStringLiteral("creator"));
    }
    if (m_userRole == QLatin1String("admin")) {
        m_tabs->addTab(QStringLiteral("Все"));
        m_tabs->setTabData(m_tabs->count() - 1, QStringLiteral("all"));
    }

    int selected = 0;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (m_tabs->tabData(i).toString() == previousRole) {
            selected = i;
            break;
        }
    }
    m_tabs->setCurrentIndex(selected);
}

void TasksPage::selectTab(int index)
{
    if (index < 0 || index >= m_tabs->count())
        return;
    if (m_active)
        requestTasks(false);
}

QString TasksPage::currentRole() const
{
    if (!m_tabs || m_tabs->currentIndex() < 0)
        return QStringLiteral("assignee");
    const QString role = m_tabs->tabData(m_tabs->currentIndex()).toString();
    return role.isEmpty() ? QStringLiteral("assignee") : role;
}

QString TasksPage::statusFilter() const
{
    return m_statusFilter ? m_statusFilter->currentData().toString() : QString();
}

QString TasksPage::priorityFilter() const
{
    return m_priorityFilter ? m_priorityFilter->currentData().toString() : QString();
}

void TasksPage::requestTasks(bool append)
{
    if (!m_active)
        return;
    if (m_loading) {
        if (!append)
            m_refreshAfterResponse = true;
        return;
    }
    if (append && (!m_hasMore || m_nextCursor.isEmpty()))
        return;

    m_loading = true;
    m_appendRequest = append;
    m_requestedRole = currentRole();
    m_refreshButton->setEnabled(false);
    m_loadMoreButton->setEnabled(false);
    m_errorLabel->hide();
    m_api->listTasks(m_requestedRole, statusFilter(), priorityFilter(),
                     m_overdueFilter->isChecked(),
                     append ? m_nextCursor : QString(), 50);
}

void TasksPage::handleTasksReceived(const QString &role, const QJsonArray &tasks,
                                    bool hasMore, const QString &nextCursor)
{
    m_loading = false;
    m_refreshButton->setEnabled(true);
    m_loadMoreButton->setEnabled(true);
    if (role != m_requestedRole || role != currentRole()) {
        if (m_active) {
            m_refreshAfterResponse = false;
            QTimer::singleShot(0, this, [this]() { requestTasks(false); });
        }
        return;
    }

    const bool append = m_appendRequest;
    if (!append) {
        m_tasksById.clear();
        m_order.clear();
    }
    for (const QJsonValue &value : tasks) {
        const QJsonObject task = value.toObject();
        const QString id = task.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            continue;
        if (!m_tasksById.contains(id))
            m_order.append(id);
        m_tasksById.insert(id, task);
    }
    m_hasMore = hasMore;
    m_nextCursor = hasMore ? nextCursor : QString();
    m_loadMoreButton->setVisible(m_hasMore && !m_nextCursor.isEmpty());
    populate();

    if (!m_pendingOpenTaskId.isEmpty() && m_tasksById.contains(m_pendingOpenTaskId)) {
        selectTask(m_pendingOpenTaskId);
        m_pendingOpenTaskId.clear();
    } else if (!m_pendingOpenTaskId.isEmpty() && !append) {
        m_api->getTask(m_pendingOpenTaskId);
    }

    emit statusMessage(
                QStringLiteral("Заданий: %1").arg(m_order.size()), 3000);

    if (m_refreshAfterResponse) {
        m_refreshAfterResponse = false;
        QTimer::singleShot(0, this, [this]() { requestTasks(false); });
    }
}

void TasksPage::handleTasksFailed(const QString &role, const QString &message)
{
    m_loading = false;
    m_refreshButton->setEnabled(true);
    m_loadMoreButton->setEnabled(true);
    if (role != m_requestedRole) {
        if (m_active)
            QTimer::singleShot(0, this, [this]() { requestTasks(false); });
        return;
    }
    m_errorLabel->setText(
                QStringLiteral("Не удалось загрузить задания: %1").arg(message));
    m_errorLabel->show();
    emit statusMessage(m_errorLabel->text(), 8000);
    if (m_refreshAfterResponse) {
        m_refreshAfterResponse = false;
        QTimer::singleShot(0, this, [this]() { requestTasks(false); });
    }
}

void TasksPage::handleTaskFetched(const QJsonObject &task)
{
    const QString id = task.value(QStringLiteral("id")).toString();
    if (id.isEmpty())
        return;
    const bool requested = m_pendingOpenTaskId == id;
    if (!m_tasksById.contains(id) && !requested)
        return;
    if (!m_tasksById.contains(id))
        m_order.append(id);
    m_tasksById.insert(id, task);
    populate();
    if (requested) {
        selectTask(id);
        m_pendingOpenTaskId.clear();
    }
}

void TasksPage::handleTaskActionFailed(const QString &operation,
                                       const QString &message)
{
    if (operation == QLatin1String("getTask")) {
        m_pendingOpenTaskId.clear();
    }
    m_errorLabel->setText(message);
    m_errorLabel->show();
    emit statusMessage(message, 8000);
    updateActions();
}

void TasksPage::populate()
{
    const QString keep = m_selectedTaskId;
    const QSignalBlocker blocker(m_list);
    m_list->clear();

    for (const QString &id : m_order) {
        const auto it = m_tasksById.constFind(id);
        if (it == m_tasksById.constEnd())
            continue;
        const QJsonObject task = it.value();
        const QString priority = task.value(QStringLiteral("priority")).toString();
        const QString status = task.value(QStringLiteral("status")).toString();
        const bool overdue = TaskRules::isTaskOverdue(task);
        const bool finished = status == QLatin1String("done")
                || status == QLatin1String("cancelled");

        QTreeWidgetItem *item = new QTreeWidgetItem(m_list);
        item->setData(kTaskIdColumn, kTaskIdRole, id);
        item->setText(0, TaskRules::priorityLabel(priority));
        item->setText(1, task.value(QStringLiteral("title")).toString());
        item->setText(2, userName(task.value(QStringLiteral("assignee_id")).toString()));
        item->setText(3, TaskRules::dueSummary(task));
        QString statusText = TaskRules::statusLabel(status);
        if (overdue)
            statusText = QStringLiteral("Просрочено · ") + statusText;
        item->setText(4, statusText);

        const QColor color(TaskRules::priorityColor(priority));
        item->setBackground(0, QBrush(color));
        item->setForeground(0, QBrush(QColor(TaskRules::priorityTextColor(priority))));
        QFont priorityFont = item->font(0);
        priorityFont.setBold(true);
        item->setFont(0, priorityFont);
        if (overdue) {
            item->setForeground(3, QBrush(QColor(QStringLiteral("#b00020"))));
            item->setForeground(4, QBrush(QColor(QStringLiteral("#b00020"))));
            QFont bold = item->font(4);
            bold.setBold(true);
            item->setFont(4, bold);
        }
        if (finished) {
            item->setForeground(1, QBrush(QColor(QStringLiteral("#7b8b9a"))));
        }
        QString tooltip = task.value(QStringLiteral("description")).toString();
        if (tooltip.isEmpty())
            tooltip = task.value(QStringLiteral("title")).toString();
        item->setToolTip(1, Qt::convertFromPlainText(tooltip));
    }

    if (!keep.isEmpty())
        selectTask(keep);
    else if (m_list->topLevelItemCount() > 0)
        m_list->setCurrentItem(m_list->topLevelItem(0));

    m_selectedTaskId = m_list->currentItem()
            ? m_list->currentItem()->data(kTaskIdColumn, kTaskIdRole).toString()
            : QString();
    updateDetails();
    updateActions();
}

void TasksPage::updateDetails()
{
    const QJsonObject task = selectedTask();
    if (task.isEmpty()) {
        m_detailTitle->setText(QStringLiteral("Выберите задание"));
        m_detailTitle->setStyleSheet(QStringLiteral("color: #1f3b57;"));
        m_detailMeta->clear();
        m_detailDescription->clear();
        m_history->clear();
        return;
    }

    const QString priority = task.value(QStringLiteral("priority")).toString();
    m_detailTitle->setText(task.value(QStringLiteral("title")).toString());
    m_detailTitle->setStyleSheet(
                QStringLiteral("color: #1f3b57; border-left: 4px solid %1;"
                               " padding-left: 8px;")
                .arg(TaskRules::priorityColor(priority)));

    QStringList meta;
    meta.append(QStringLiteral("Приоритет: %1").arg(TaskRules::priorityLabel(priority)));
    meta.append(QStringLiteral("Исполнитель: %1")
                .arg(userName(task.value(QStringLiteral("assignee_id")).toString())));
    meta.append(QStringLiteral("Создатель: %1")
                .arg(userName(task.value(QStringLiteral("creator_id")).toString())));
    meta.append(TaskRules::dueSummary(task));
    meta.append(QStringLiteral("Статус: %1").arg(
                    TaskRules::statusLabel(task.value(QStringLiteral("status")).toString())));
    if (TaskRules::isTaskOverdue(task))
        meta.append(QStringLiteral("Просрочено"));
    const QString created = Format::dateTime(
                task.value(QStringLiteral("created_at")).toString());
    if (!created.isEmpty())
        meta.append(QStringLiteral("Создано: %1").arg(created));
    m_detailMeta->setText(meta.join(QStringLiteral("\n")));

    QString description = task.value(QStringLiteral("description")).toString().trimmed();
    if (description.isEmpty())
        description = QStringLiteral("Описание не задано.");
    m_detailDescription->setPlainText(description);

    QStringList history;
    const QJsonArray events = task.value(QStringLiteral("events")).toArray();
    for (const QJsonValue &value : events) {
        const QJsonObject event = value.toObject();
        QString line = Format::dateTime(
                    event.value(QStringLiteral("created_at")).toString());
        if (!line.isEmpty())
            line += QStringLiteral(" — ");
        line += TaskRules::eventTypeLabel(
                    event.value(QStringLiteral("type")).toString());
        const QString actor = userName(
                    event.value(QStringLiteral("actor_id")).toString());
        if (!actor.isEmpty() && actor != QStringLiteral("Сотрудник"))
            line += QStringLiteral(" · %1").arg(actor);
        const QString comment = event.value(QStringLiteral("comment")).toString();
        if (!comment.isEmpty())
            line += QStringLiteral(": %1").arg(comment);
        history.append(line);
    }
    m_history->setPlainText(history.isEmpty()
                            ? QStringLiteral("История изменений недоступна.")
                            : history.join(QStringLiteral("\n")));
}

void TasksPage::updateActions()
{
    const QJsonObject task = selectedTask();
    const bool hasTask = !task.isEmpty();
    const QString assignee =
            task.value(QStringLiteral("assignee_id")).toString();
    const QString status = task.value(QStringLiteral("status")).toString();
    const bool activeStatus = status != QLatin1String("done")
            && status != QLatin1String("cancelled");

    m_takeButton->setEnabled(hasTask && assignee == m_userId
                             && status == QLatin1String("new"));
    m_doneButton->setEnabled(hasTask && activeStatus && canChangeStatus(task));
    m_cancelButton->setEnabled(hasTask && canCancel(task));
    m_reopenButton->setEnabled(hasTask && canReopen(task));
    m_openChatButton->setEnabled(
                hasTask && !task.value(QStringLiteral("chat_id")).toString().isEmpty());
}

void TasksPage::selectTask(const QString &taskId)
{
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = m_list->topLevelItem(i);
        if (item->data(kTaskIdColumn, kTaskIdRole).toString() != taskId)
            continue;
        m_list->setCurrentItem(item);
        m_selectedTaskId = taskId;
        updateDetails();
        updateActions();
        return;
    }
}

QJsonObject TasksPage::selectedTask() const
{
    if (m_selectedTaskId.isEmpty())
        return QJsonObject();
    return m_tasksById.value(m_selectedTaskId);
}

QString TasksPage::userName(const QString &userId) const
{
    if (userId.isEmpty())
        return QStringLiteral("Сотрудник");
    if (userId == m_userId && !m_user.isEmpty())
        return Format::userDisplayName(m_user);
    const auto it = m_users.constFind(userId);
    if (it != m_users.constEnd())
        return Format::userDisplayName(it.value());
    return QStringLiteral("Сотрудник");
}

bool TasksPage::canChangeStatus(const QJsonObject &task) const
{
    if (task.isEmpty())
        return false;
    const QString status = task.value(QStringLiteral("status")).toString();
    if (status == QLatin1String("done") || status == QLatin1String("cancelled"))
        return false;
    return task.value(QStringLiteral("assignee_id")).toString() == m_userId
            || task.value(QStringLiteral("creator_id")).toString() == m_userId
            || m_userRole == QLatin1String("admin");
}

bool TasksPage::canCancel(const QJsonObject &task) const
{
    if (task.isEmpty())
        return false;
    const QString status = task.value(QStringLiteral("status")).toString();
    if (status == QLatin1String("done") || status == QLatin1String("cancelled"))
        return false;
    return task.value(QStringLiteral("creator_id")).toString() == m_userId
            || m_userRole == QLatin1String("admin");
}

bool TasksPage::canReopen(const QJsonObject &task) const
{
    if (task.isEmpty())
        return false;
    return task.value(QStringLiteral("status")).toString() == QLatin1String("done")
            && (task.value(QStringLiteral("creator_id")).toString() == m_userId
                || m_userRole == QLatin1String("admin"));
}

void TasksPage::changeStatus(const QString &status)
{
    const QJsonObject task = selectedTask();
    const QString taskId = task.value(QStringLiteral("id")).toString();
    if (taskId.isEmpty())
        return;
    m_api->changeTaskStatus(taskId, status);
    emit statusMessage(QStringLiteral("Изменение статуса…"), 3000);
    updateActions();
}

void TasksPage::cancelTask()
{
    const QJsonObject task = selectedTask();
    const QString taskId = task.value(QStringLiteral("id")).toString();
    if (taskId.isEmpty())
        return;
    const QMessageBox::StandardButton answer = QMessageBox::question(
                this, QStringLiteral("Отмена задания"),
                QStringLiteral("Отменить задание «%1»?")
                .arg(task.value(QStringLiteral("title")).toString()),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;
    m_api->cancelTask(taskId);
    emit statusMessage(QStringLiteral("Отмена задания…"), 3000);
}

void TasksPage::reopenTask()
{
    const QJsonObject task = selectedTask();
    const QString taskId = task.value(QStringLiteral("id")).toString();
    if (taskId.isEmpty())
        return;
    m_api->reopenTask(taskId);
    emit statusMessage(QStringLiteral("Переоткрытие задания…"), 3000);
}
