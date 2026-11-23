#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QJsonArray>
#include <QJsonObject>
#include <QMainWindow>

class QAction;
class QCloseEvent;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QStackedWidget;
class ApiClient;
class LoginWidget;
class TrayController;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Used by --minimized (autostart): the login dialog is not shown until
    // the user clicks the tray icon.
    void startMinimized();

    // Brings the window to the foreground from a tray click or a second
    // process instance.
    void showAndActivate();

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void handleLoginRequested(const QString &serverUrl,
                              const QString &username,
                              const QString &password);
    void handleLoginSucceeded(const QJsonObject &user, const QJsonObject &server);
    void handleLoginFailed(const QString &message);
    void handleChatsReceived(const QJsonArray &chats);
    void handleChatsFailed(const QString &message);
    void handleAuthenticationLost(const QString &message);
    void handleChatSelection(QListWidgetItem *current, QListWidgetItem *previous);
    void toggleWindow();
    void logoutCurrentUser();
    void quitApplication();
    void showAbout();

private:
    QWidget *createChatPage();
    void createMenus();
    void updateUserUi();
    void updateUnreadBadge();
    void showTrayHintOnce();
    void saveUiState();
    QString chatTitle(const QJsonObject &chat) const;
    static QString chatSubtitle(const QJsonObject &chat);
    static int chatUnread(const QJsonObject &chat);

    ApiClient *m_api;
    TrayController *m_tray;
    QStackedWidget *m_stack;
    LoginWidget *m_loginPage;
    QWidget *m_chatPage;
    QListWidget *m_chatList;
    QLabel *m_chatHeading;
    QLabel *m_chatDetails;
    QLabel *m_userLabel;
    QLabel *m_serverLabel;
    QLabel *m_connectionLabel;
    QAction *m_logoutAction;
    QAction *m_hideToTrayAction;
    QJsonArray m_chats;
    bool m_quitRequested;
};

#endif // MAINWINDOW_H
