#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QJsonArray>
#include <QJsonObject>
#include <QMainWindow>

class QAction;
class QCloseEvent;
class QLabel;
class QStackedWidget;

class ApiClient;
class ChatPage;
class LoginWidget;
class SavedPage;
class TasksPage;
class TrayController;
class WsClient;

// Main application window. Owns the session, realtime connection and the
// stacked pages: login, chats, tasks and favourites. Feature-limited legacy
// client for Windows 7 SP1.
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // --minimized (autostart): the login window is not shown until the user
    // clicks the tray icon.
    void startMinimized();
    void showAndActivate();

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void setupUi();
    void createMenus();
    void createStatusBar();

    void handleLoginRequested(const QString &serverUrl, const QString &username,
                              const QString &password);
    void handleLoginSucceeded(const QJsonObject &user, const QJsonObject &server);
    void handleLoginFailed(const QString &message);
    void handlePasswordChangeRequired(const QString &message);
    void handlePasswordChanged();
    void handlePasswordChangeFailed(const QString &message);
    void handleSessionRefreshed();
    void handleSessionExpired(const QString &message);
    void handleUsersReceived(const QJsonArray &users);

    void startRealtime();
    void stopRealtime();
    void updateUserUi();
    void updateConnectionState(int state);
    void showChatsPage();
    void showTasksPage();
    void showSavedPage();
    void openChat(const QString &chatId);
    void refreshCurrentPage();
    void refreshTasksIfVisible();
    void showAbout();
    void toggleWindow();
    void logoutCurrentUser();
    void quitApplication();
    void endSession(const QString &message, bool notifyServer);
    void saveUiState();
    void showTrayHintOnce();
    void updateUnreadBadge(int unread);

    ApiClient *m_api;
    WsClient *m_ws;
    TrayController *m_tray;
    QStackedWidget *m_stack;
    LoginWidget *m_loginPage;
    ChatPage *m_chatPage;
    TasksPage *m_tasksPage;
    SavedPage *m_savedPage;

    QLabel *m_userLabel;
    QLabel *m_serverLabel;
    QLabel *m_connectionLabel;
    QAction *m_chatsAction;
    QAction *m_tasksAction;
    QAction *m_savedAction;
    QAction *m_refreshAction;
    QAction *m_logoutAction;
    QAction *m_hideToTrayAction;
    QAction *m_quitAction;

    QJsonObject m_user;
    QString m_pendingServer;
    QString m_pendingUsername;
    QString m_pendingPassword;
    QString m_pendingNewPassword;
    bool m_loggedIn;
    bool m_quitRequested;
    bool m_realtimeBlocked;
};

#endif // MAINWINDOW_H
