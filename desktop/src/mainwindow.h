#pragma once

#include <QJsonObject>
#include <QMainWindow>

class QAction;
class QLabel;
class QListWidget;
class QStackedWidget;
class QWidget;

class ApiClient;
class AppConfig;
class LoginWidget;
class TrayController;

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
    QWidget *createChatsPage();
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
    void logoutAccount();
    void quitApplication();

    AppConfig *m_config = nullptr;
    ApiClient *m_api = nullptr;
    TrayController *m_tray = nullptr;
    QStackedWidget *m_stack = nullptr;
    LoginWidget *m_login = nullptr;
    QWidget *m_chatsPage = nullptr;
    QListWidget *m_chatList = nullptr;
    QLabel *m_chatTitle = nullptr;
    QLabel *m_chatPlaceholder = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_userLabel = nullptr;
    QAction *m_logoutAction = nullptr;

    bool m_loggedIn = false;
    bool m_quitRequested = false;
    bool m_trayMessageShown = false;
    QString m_serverName;
};
