#pragma once

#include "models.h"

#include <QHash>
#include <QString>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QTabBar;
class QTextEdit;
class QTimer;
class QWidget;

class ApiClient;

// Раздел «Задания»: вкладки «Мои», «Выданные мной», «Все»; фильтры,
// смена статуса, отмена и переоткрытие. Список всегда загружается из API —
// локального кэша заданий в этой итерации нет.
class TasksPage : public QWidget
{
    Q_OBJECT

public:
    explicit TasksPage(ApiClient *api, QWidget *parent = nullptr);

    void start(const QJsonObject &user);
    void stop();
    void refresh();
    void updateCurrentUser(const QJsonObject &user);
    bool isActive() const;

    // Открыть задание, пришедшее из карточки в чате.
    void openTask(const Task &task);

public slots:
    // Обновление из WS-события task.* (через ChatPage) или HTTP-ответа.
    void applyTaskUpdate(const Task &task);

signals:
    void backRequested();
    void statusMessage(const QString &message, int timeoutMs);
    void openChatRequested(const QString &chatId);
    void activeTaskCountChanged(int count);

protected:
    void showEvent(QShowEvent *event) override;

private:
    struct ListFilter
    {
        QString status;
        QString priority;
        bool overdueOnly = false;
    };

    void setupUi();
    QWidget *createListPanel();
    QWidget *createDetailPanel();
    void rebuildTabs();
    void selectTab(int index);
    QString currentRole() const;
    ListFilter currentFilter() const;

    void requestTasks(bool append = false);
    void handleTasksReceived(const QString &role, const QVector<Task> &tasks,
                             bool hasMore, const QString &nextCursor);
    void handleRequestFailed(const QString &operation, const QString &message,
                             const QString &code, int httpStatus);
    void handleUsersReceived(const QVector<UserSummary> &users, bool hasMore);

    void populateList();
    void updateItem(QListWidgetItem *item, const Task &task);
    void updateDetails();
    void updateActions();
    void selectTask(const QString &taskId);
    Task selectedTask() const;
    QString userName(const QString &userId) const;
    bool canChangeStatus(const Task &task) const;
    bool canCancel(const Task &task) const;
    bool canReopen(const Task &task) const;
    void scheduleRefresh();
    void setBusy(bool busy);
    void showError(const QString &message);

    ApiClient *m_api = nullptr;
    bool m_active = false;
    bool m_loading = false;
    bool m_appendRequest = false;
    bool m_dirty = false;
    QString m_currentUserId;
    QString m_currentDisplayName;
    QString m_currentRole;
    QString m_selectedTaskId;
    QString m_nextCursor;
    QString m_requestedRole;
    QHash<QString, Task> m_tasksById;
    QHash<QString, UserSummary> m_users;
    QVector<QString> m_tabRoles;
    QVector<QString> m_orderedTaskIds;

    QLabel *m_heading = nullptr;
    QPushButton *m_refreshButton = nullptr;
    QTabBar *m_tabs = nullptr;
    QComboBox *m_statusFilter = nullptr;
    QComboBox *m_priorityFilter = nullptr;
    QCheckBox *m_overdueFilter = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_errorLabel = nullptr;
    QListWidget *m_list = nullptr;
    QPushButton *m_loadMoreButton = nullptr;

    QLabel *m_detailTitle = nullptr;
    QLabel *m_detailPriority = nullptr;
    QLabel *m_detailOverdue = nullptr;
    QLabel *m_detailDescription = nullptr;
    QLabel *m_detailInfo = nullptr;
    QLabel *m_detailHint = nullptr;
    QTextEdit *m_history = nullptr;
    QPushButton *m_takeButton = nullptr;
    QPushButton *m_doneButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QPushButton *m_reopenButton = nullptr;
    QPushButton *m_openChatButton = nullptr;
    QTimer *m_refreshTimer = nullptr;
};
