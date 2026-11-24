#pragma once

#include <QJsonObject>
#include <QMainWindow>

class QAction;
class QFrame;
class QLabel;
class QMenu;
class QPushButton;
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
    void onLoginSucceeded(const QJsonObject &user, const QJsonObject &server,
                          bool mustChangePassword);
    void onHealthSucceeded(const QJsonObject &info);
    void onMeReceived(const QJsonObject &user);
    void onRequestFailed(const QString &operation, const QString &message);
    void onSessionRefreshed();
    void onRefreshFailed(const QString &message, bool sessionRejected);
    void onPairingStarted(const QJsonObject &pairing);
    void onPasswordChangeRequired();
    void onClientUpdateChecked(const QJsonObject &info);
    void logoutAccount();
    void endSession(const QString &reason, bool notifyServer);
    void quitApplication();
    void showConnectionSettings();

    bool applyTlsSettings(const QString &caFile, const QString &fingerprint,
                          QString *errorMessage = nullptr);
    bool applyTlsFromLogin();
    void tryRestoreSession();
    void completeLogin(const QJsonObject &user, const QJsonObject &server);
    void promptForTemporaryPassword();
    void showUpdateBanner(const QJsonObject &info);
    void hideUpdateBanner();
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
    QAction *m_tasksAction = nullptr;
    QAction *m_chatsPageAction = nullptr;
    QAction *m_pairAction = nullptr;
    QAction *m_rdpSettingsAction = nullptr;
    QMenu *m_accountMenu = nullptr;
    QMenu *m_devicesMenu = nullptr;
    QMenu *m_adminMenu = nullptr;
    QAction *m_adminUsersAction = nullptr;
    QAction *m_adminStorageAction = nullptr;
    QAction *m_adminAuditAction = nullptr;
    QFrame *m_updateBanner = nullptr;
    QLabel *m_updateLabel = nullptr;
    QPushButton *m_updateButton = nullptr;
    QPushButton *m_updateDismissButton = nullptr;
    QString m_updateDownloadUrl;
    QString m_updateVersion;

    bool m_loggedIn = false;
    bool m_quitRequested = false;
    bool m_trayMessageShown = false;
    bool m_restoringSession = false;
    bool m_startupProfilePending = false;
    bool m_pairingPending = false;
    bool m_passwordPromptOpen = false;
    bool m_mustChangePassword = false;
    QString m_pendingLoginPassword;
    QString m_serverName;
    QString m_currentRole;
    QJsonObject m_pendingLoginUser;
    QJsonObject m_pendingLoginServer;
    QJsonObject m_restoredUser;
    QJsonObject m_currentUser;
};
