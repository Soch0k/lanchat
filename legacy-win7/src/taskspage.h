#ifndef TASKSPAGE_H
#define TASKSPAGE_H

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QTabBar;
class QTextEdit;
class QTreeWidget;
class QTreeWidgetItem;

class ApiClient;

// «Задания»: вкладки «Мои», «Выданные мной» (manager/admin) и «Все» (admin),
// фильтры, смена статуса и карточка с историей. Список всегда загружается из
// API; локального кэша заданий нет. Исполнитель назначается на сервере по
// контексту и в этом разделе не редактируется.
class TasksPage : public QWidget
{
    Q_OBJECT

public:
    explicit TasksPage(ApiClient *api, QWidget *parent = nullptr);

    void start(const QJsonObject &user);
    void stop();
    void refresh();
    void setUsers(const QJsonArray &users);
    void openTask(const QString &taskId);

signals:
    void backRequested();
    void openChatRequested(const QString &chatId);
    void statusMessage(const QString &message, int timeoutMs);

private:
    void setupUi();
    void rebuildTabs();
    void selectTab(int index);
    QString currentRole() const;
    QString statusFilter() const;
    QString priorityFilter() const;

    void requestTasks(bool append);
    void handleTasksReceived(const QString &role, const QJsonArray &tasks,
                             bool hasMore, const QString &nextCursor);
    void handleTasksFailed(const QString &role, const QString &message);
    void handleTaskFetched(const QJsonObject &task);
    void handleTaskActionFailed(const QString &operation, const QString &message);
    void populate();
    void updateDetails();
    void updateActions();
    void selectTask(const QString &taskId);
    QJsonObject selectedTask() const;
    QString userName(const QString &userId) const;
    bool canChangeStatus(const QJsonObject &task) const;
    bool canCancel(const QJsonObject &task) const;
    bool canReopen(const QJsonObject &task) const;
    void changeStatus(const QString &status);
    void cancelTask();
    void reopenTask();

    ApiClient *m_api;
    QJsonObject m_user;
    QString m_userId;
    QString m_userRole;
    QHash<QString, QJsonObject> m_users;
    QHash<QString, QJsonObject> m_tasksById;
    QList<QString> m_order;
    QString m_selectedTaskId;
    QString m_pendingOpenTaskId;
    QString m_requestedRole;
    QString m_nextCursor;
    bool m_loading;
    bool m_hasMore;
    bool m_active;
    bool m_appendRequest;
    bool m_refreshAfterResponse;

    QTabBar *m_tabs;
    QComboBox *m_statusFilter;
    QComboBox *m_priorityFilter;
    QCheckBox *m_overdueFilter;
    QPushButton *m_refreshButton;
    QPushButton *m_loadMoreButton;
    QTreeWidget *m_list;
    QLabel *m_errorLabel;
    QLabel *m_detailTitle;
    QLabel *m_detailMeta;
    QTextEdit *m_detailDescription;
    QTextEdit *m_history;
    QPushButton *m_takeButton;
    QPushButton *m_doneButton;
    QPushButton *m_cancelButton;
    QPushButton *m_reopenButton;
    QPushButton *m_openChatButton;
};

#endif // TASKSPAGE_H
