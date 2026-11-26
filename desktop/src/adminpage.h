#pragma once

#include "models.h"

#include <QHash>
#include <QString>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDateTimeEdit;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTableWidget;
class QTimer;

class ApiClient;

// Админ-панель modern desktop. Доступна только роли admin: MainWindow
// скрывает меню, а страница дополнительно проверяет роль и очищает данные
// при выходе/смене пользователя. Пароли показываются только в одноразовом
// диалоге и не пишутся в логи.
class AdminPage : public QWidget
{
    Q_OBJECT

public:
    enum Tab
    {
        UsersTab = 0,
        StorageTab = 1,
        AuditTab = 2
    };

    explicit AdminPage(ApiClient *api, QWidget *parent = nullptr);

    void start(const QJsonObject &user);
    void stop();
    void refresh();
    void openTab(int index);
    bool isAdmin() const;
    QString currentRole() const;

signals:
    void backRequested();
    void statusMessage(const QString &message, int timeoutMs);
    void accessDenied();

private:
    void setupUi();
    QWidget *createUsersTab();
    QWidget *createStorageTab();
    QWidget *createAuditTab();
    QWidget *createStatusPanel();
    void refreshCurrentTab();

    void requestUsers(bool append = false);
    void populateUsers();
    void updateUserActions();
    AdminUser selectedUser() const;
    QString userNameForId(const QString &userId) const;
    void createUser();
    void editSelectedUser();
    void toggleSelectedUser();
    void deleteSelectedUser();
    void resetSelectedPassword();
    void revokeSelectedSessions();
    void showSelectedSessions();
    void showSelectedRdpInfo();
    void handleUsersReceived(const QVector<AdminUser> &users, bool hasMore,
                             const QString &nextCursor, int nextOffset);
    void upsertUser(const AdminUser &user);
    void showOneTimePassword(const QString &password,
                             const QString &title);

    void requestStorage();
    void applyStorageSettings(const StorageSettings &settings);
    void applyStorageUsage(const StorageUsage &usage);
    void updateStorageEditors();
    void updateStorageSummary();
    bool collectStorageSettings(StorageSettings *settings,
                                QString *error) const;
    void saveStorageSettings();
    void runCleanup();

    void requestAudit(bool append = false);
    void populateAudit();
    void appendAuditEntries(const QVector<AuditEntry> &entries, bool append);
    void requestStatus();
    void applyServerStatus(const AdminServerStatus &status);

    void handleRequestFailed(const QString &operation, const QString &message,
                             const QString &code, int httpStatus);
    void showUsersError(const QString &message);
    void showStorageError(const QString &message);
    void showAuditError(const QString &message);
    void clearAllData();
    void setBusy(bool busy);
    QString targetDisplay(const AuditEntry &entry) const;

    ApiClient *m_api = nullptr;
    bool m_admin = false;
    QString m_role;
    QString m_currentUserId;
    bool m_busy = false;

    QTabWidget *m_tabs = nullptr;
    QLabel *m_accessLabel = nullptr;

    // Пользователи.
    QLineEdit *m_userSearch = nullptr;
    QComboBox *m_userStatusFilter = nullptr;
    QComboBox *m_userRoleFilter = nullptr;
    QPushButton *m_usersRefreshButton = nullptr;
    QPushButton *m_createUserButton = nullptr;
    QTableWidget *m_usersTable = nullptr;
    QLabel *m_usersStatus = nullptr;
    QLabel *m_usersError = nullptr;
    QLabel *m_userSelection = nullptr;
    QPushButton *m_editUserButton = nullptr;
    QPushButton *m_toggleUserButton = nullptr;
    QPushButton *m_deleteUserButton = nullptr;
    QPushButton *m_resetPasswordButton = nullptr;
    QPushButton *m_revokeSessionsButton = nullptr;
    QPushButton *m_sessionsButton = nullptr;
    QPushButton *m_rdpInfoButton = nullptr;
    QPushButton *m_usersMoreButton = nullptr;
    QTimer *m_userSearchTimer = nullptr;
    QVector<AdminUser> m_users;
    QHash<QString, AdminUser> m_usersById;
    QString m_usersNextCursor;
    int m_usersNextOffset = 0;
    bool m_usersHasMore = false;
    bool m_usersAppendRequest = false;
    bool m_usersLoading = false;
    QString m_rdpRequestUserId;

    // Хранилище.
    QDoubleSpinBox *m_quotaSpin = nullptr;
    QDoubleSpinBox *m_extraSpin = nullptr;
    QDoubleSpinBox *m_cleanupSpin = nullptr;
    QLabel *m_quotaBytesLabel = nullptr;
    QLabel *m_extraBytesLabel = nullptr;
    QLabel *m_cleanupBytesLabel = nullptr;
    QLabel *m_storageQuotaLabel = nullptr;
    QLabel *m_storageUsageLabel = nullptr;
    QLabel *m_storageDiskLabel = nullptr;
    QLabel *m_storageCleanupLabel = nullptr;
    QLabel *m_storageWarning = nullptr;
    QLabel *m_storageBlocked = nullptr;
    QLabel *m_storageRun = nullptr;
    QLabel *m_storageError = nullptr;
    QPushButton *m_storageRefreshButton = nullptr;
    QPushButton *m_storageSaveButton = nullptr;
    QPushButton *m_cleanupButton = nullptr;
    StorageSettings m_storage;
    StorageUsage m_usage;
    bool m_storageLoaded = false;

    // Аудит.
    QLineEdit *m_auditAction = nullptr;
    QLineEdit *m_auditActor = nullptr;
    QLineEdit *m_auditTarget = nullptr;
    QCheckBox *m_auditPeriodCheck = nullptr;
    QDateTimeEdit *m_auditFrom = nullptr;
    QDateTimeEdit *m_auditTo = nullptr;
    QSpinBox *m_auditLimit = nullptr;
    QPushButton *m_auditRefreshButton = nullptr;
    QPushButton *m_auditMoreButton = nullptr;
    QTableWidget *m_auditTable = nullptr;
    QLabel *m_auditStatus = nullptr;
    QLabel *m_auditError = nullptr;
    QVector<AuditEntry> m_auditEntries;
    QHash<QString, AuditEntry> m_auditById;
    QString m_auditNextCursor;
    int m_auditNextOffset = 0;
    bool m_auditHasMore = false;
    bool m_auditAppendRequest = false;
    bool m_auditLoading = false;

    // Статус.
    QLabel *m_statusServer = nullptr;
    QLabel *m_statusVersion = nullptr;
    QLabel *m_statusProtocol = nullptr;
    QLabel *m_statusEpoch = nullptr;
    QLabel *m_statusUptime = nullptr;
    QLabel *m_statusDb = nullptr;
    QLabel *m_statusStorage = nullptr;
    QLabel *m_statusDisk = nullptr;
    QLabel *m_statusWs = nullptr;
    QLabel *m_statusTime = nullptr;
    QLabel *m_statusState = nullptr;
    QLabel *m_statusError = nullptr;
    QPushButton *m_statusRefreshButton = nullptr;
    AdminServerStatus m_serverStatus;
    bool m_statusRequested = false;
};
