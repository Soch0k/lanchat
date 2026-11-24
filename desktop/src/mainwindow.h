#pragma once

#include <QJsonObject>
#include <QMainWindow>

class QAction;
class QLabel;
class QMenu;
class QStackedWidget;
class QWidget;

class AdminPage;
class ApiClient;
class AppConfig;
class Cache;
class ChatPage;
class LoginWidget;
class TasksPage;
class TrayController;
class WsClient;
struct Task;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(AppConfig *config, QWidget *parent = nullptr);

    void showWindow();
    void showTrayStartupHint();
    bool trayAvailable() const;

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void setupUi();
    void updateUserStatus(const QJsonObject &user);
    QString userDisplayName(const QJsonObject &user) const;
    void showAbout();

    void onLoginRequested(const QString &serverUrl, const QString &username,
                          const QString &password);
    void onHealthRequested(const QString &serverUrl);
    void onLoginSucceeded(const QJsonObject &user, const QJsonObject &server);
    void onHealthSucceeded(const QJsonObject &info);
    void onMeReceived(const QJsonObject &user);
    void onRequestFailed(const QString &operation, const QString &message);
    void onSessionRefreshed();
    void onRefreshFailed(const QString &message, bool sessionRejected);
    void onPairingStarted(const QJsonObject &pairing);
    void logoutAccount();
    void endSession(const QString &reason, bool notifyServer);
    void quitApplication();

    bool applyTlsSettings(const QString &caFile, const QString &fingerprint,
                          QString *errorMessage = nullptr);
    bool applyTlsFromLogin();
    void tryRestoreSession();
    void completeLogin(const QJsonObject &user, const QJsonObject &server);
    void updatePairingAvailability();
    void startPairing();
    void showChatsPage();
    void showTasksPage();
    void showAdminPage(int tab);
    void showRdpSettings();
    void updateAdminAccess(const QJsonObject &user);
    void onTaskBadgeChanged(int count);
    void onTaskNotification(const QString &title, const QString &text,
                            bool urgent);
    void onTaskOpenRequested(const Task &task);

    AppConfig *m_config = nullptr;
    ApiClient *m_api = nullptr;
    Cache *m_cache = nullptr;
    WsClient *m_ws = nullptr;
    TrayController *m_tray = nullptr;
    QStackedWidget *m_stack = nullptr;
    LoginWidget *m_login = nullptr;
    ChatPage *m_chatPage = nullptr;
    TasksPage *m_tasksPage = nullptr;
    AdminPage *m_adminPage = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_userLabel = nullptr;
    QAction *m_logoutAction = nullptr;
    QAction *m_newChatAction = nullptr;
    QAction *m_savedAction = nullptr;
    QAction *m_refreshAction = nullptr;
    QAction *m_tasksAction = nullptr;
    QAction *m_chatsPageAction = nullptr;
    QAction *m_pairAction = nullptr;
    QAction *m_rdpSettingsAction = nullptr;
    QMenu *m_devicesMenu = nullptr;
    QMenu *m_adminMenu = nullptr;
    QAction *m_adminUsersAction = nullptr;
    QAction *m_adminStorageAction = nullptr;
    QAction *m_adminAuditAction = nullptr;

    bool m_loggedIn = false;
    bool m_quitRequested = false;
    bool m_trayMessageShown = false;
    bool m_restoringSession = false;
    bool m_startupProfilePending = false;
    bool m_pairingPending = false;
    QString m_serverName;
    QString m_currentRole;
    QJsonObject m_restoredUser;
    QJsonObject m_currentUser;
};
