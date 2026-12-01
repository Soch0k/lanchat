#include "mainwindow.h"

#include "apiclient.h"
#include "chatpage.h"
#include "loginwidget.h"
#include "savedpage.h"
#include "taskspage.h"
#include "traycontroller.h"
#include "wsclient.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QInputDialog>
#include <QKeySequence>
#include <QLineEdit>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QScreen>
#include <QSettings>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>

#ifdef Q_OS_WIN
#  include <windows.h>
#endif

namespace {
QString baseWindowTitle()
{
    return QStringLiteral("ЛанЧат — Windows 7");
}

QString userNameFromJson(const QJsonObject &user)
{
    QString name = user.value(QStringLiteral("full_name")).toString().trimmed();
    if (name.isEmpty())
        name = user.value(QStringLiteral("username")).toString().trimmed();
    if (name.isEmpty())
        name = QStringLiteral("Пользователь");
    return name;
}
} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_api(new ApiClient(this))
    , m_ws(new WsClient(this))
    , m_tray(new TrayController(this))
    , m_stack(nullptr)
    , m_loginPage(nullptr)
    , m_chatPage(nullptr)
    , m_tasksPage(nullptr)
    , m_savedPage(nullptr)
    , m_userLabel(nullptr)
    , m_serverLabel(nullptr)
    , m_connectionLabel(nullptr)
    , m_chatsAction(nullptr)
    , m_tasksAction(nullptr)
    , m_savedAction(nullptr)
    , m_refreshAction(nullptr)
    , m_logoutAction(nullptr)
    , m_hideToTrayAction(nullptr)
    , m_quitAction(nullptr)
    , m_loggedIn(false)
    , m_quitRequested(false)
    , m_realtimeBlocked(false)
{
    setWindowTitle(baseWindowTitle());
    setWindowIcon(TrayController::applicationIcon());
    setMinimumSize(820, 520);
    resize(1040, 680);

    QSettings settings;
    const QByteArray geometry = settings.value(QStringLiteral("ui/geometry")).toByteArray();
    if (!geometry.isEmpty()) {
        restoreGeometry(geometry);
    } else if (QScreen *screen = QApplication::primaryScreen()) {
        const QSize available = screen->availableGeometry().size();
        resize(qMin(1040, available.width() - 40),
               qMin(680, available.height() - 40));
    }

    setupUi();
    createMenus();
    createStatusBar();

    connect(m_loginPage, &LoginWidget::loginRequested,
            this, &MainWindow::handleLoginRequested);
    connect(m_api, &ApiClient::loginSucceeded,
            this, &MainWindow::handleLoginSucceeded);
    connect(m_api, &ApiClient::loginFailed,
            this, &MainWindow::handleLoginFailed);
    connect(m_api, &ApiClient::passwordChangeRequired,
            this, &MainWindow::handlePasswordChangeRequired);
    connect(m_api, &ApiClient::passwordChanged,
            this, &MainWindow::handlePasswordChanged);
    connect(m_api, &ApiClient::passwordChangeFailed,
            this, &MainWindow::handlePasswordChangeFailed);
    connect(m_api, &ApiClient::sessionRefreshed,
            this, &MainWindow::handleSessionRefreshed);
    connect(m_api, &ApiClient::sessionExpired,
            this, &MainWindow::handleSessionExpired);
    connect(m_api, &ApiClient::usersReceived, this,
            [this](const QJsonArray &users, bool, const QString &) {
        handleUsersReceived(users);
    });
    connect(m_api, &ApiClient::usersFailed, this, [this](const QString &message) {
        statusBar()->showMessage(
                    QStringLiteral("Не удалось загрузить справочник: %1").arg(message),
                    8000);
    });
    connect(m_api, &ApiClient::downloadFailed, this,
            [this](const QString &, const QString &, const QString &message,
                   const QString &) {
        statusBar()->showMessage(message, 8000);
    });
    connect(m_api, &ApiClient::requestFailed, this,
            [this](const QString &operation, const QString &message,
                   const QString &, int) {
        if (operation == QLatin1String("refreshSession"))
            statusBar()->showMessage(
                        QStringLiteral("Не удалось обновить сессию: %1").arg(message),
                        8000);
    });

    connect(m_ws, &WsClient::stateChanged, this,
            [this](WsClient::State state) {
        updateConnectionState(static_cast<int>(state));
    });
    connect(m_ws, &WsClient::helloReceived, this,
            [this](qint64 seq, const QString &epoch, const QString &time) {
        m_chatPage->handleWsHello(seq, epoch, time);
    });
    connect(m_ws, &WsClient::eventReceived, this,
            [this](const QString &type, qint64 seq, const QJsonObject &data,
                   const QString &) {
        m_chatPage->handleWsEvent(type, data, seq);
        if (m_loggedIn && m_stack->currentWidget() == m_savedPage
                && (type == QLatin1String("file.deleted")
                    || type == QLatin1String("attachment.deleted")
                    || type == QLatin1String("message.deleted"))) {
            m_savedPage->refresh();
        }
    });
    connect(m_ws, &WsClient::eventGapDetected, this,
            [this](qint64 expectedSeq, qint64) {
        if (!m_loggedIn)
            return;
        m_api->sync(qMax<qint64>(0, expectedSeq - 1),
                    m_ws->serverEpoch(), 500);
    });
    connect(m_ws, &WsClient::tokenExpired, this, [this]() {
        if (!m_loggedIn)
            return;
        statusBar()->showMessage(QStringLiteral("Обновление сессии…"), 4000);
        updateConnectionState(static_cast<int>(WsClient::State::Connecting));
        m_api->refreshSession();
    });
    connect(m_ws, &WsClient::sessionRevoked, this, [this]() {
        endSession(QStringLiteral("Сессия отозвана или пользователь отключён. "
                                  "Войдите снова."), false);
    });
    connect(m_ws, &WsClient::protocolUnsupported, this,
            [this](int serverProtocol) {
        m_realtimeBlocked = true;
        QMessageBox::warning(
                    this, QStringLiteral("Онлайн-обновления"),
                    QStringLiteral("Сервер не поддерживает версию протокола "
                                   "этого клиента (protocol=%1). Онлайн-"
                                   "обновления отключены; перезапустите клиент "
                                   "после обновления.").arg(serverProtocol));
        m_ws->close();
        statusBar()->showMessage(
                    QStringLiteral("Онлайн-обновления: версия не поддерживается."),
                    0);
    });
    connect(m_ws, &WsClient::errorOccurred, this, [this](const QString &message) {
        statusBar()->showMessage(message, 8000);
    });

    connect(m_chatPage, &ChatPage::unreadCountChanged,
            this, &MainWindow::updateUnreadBadge);
    connect(m_chatPage, &ChatPage::notificationRequested, this,
            [this](const QString &title, const QString &text, bool urgent) {
        m_tray->notify(title, text, urgent);
    });
    connect(m_chatPage, &ChatPage::tasksPageRequested,
            this, &MainWindow::showTasksPage);
    connect(m_chatPage, &ChatPage::savedPageRequested,
            this, &MainWindow::showSavedPage);
    connect(m_chatPage, &ChatPage::taskOpenRequested, this,
            [this](const QString &taskId) {
        showTasksPage();
        m_tasksPage->openTask(taskId);
    });
    connect(m_chatPage, &ChatPage::tasksChanged,
            this, &MainWindow::refreshTasksIfVisible);
    connect(m_chatPage, &ChatPage::statusMessage, this,
            [this](const QString &message, int timeout) {
        statusBar()->showMessage(message, timeout);
    });

    connect(m_tasksPage, &TasksPage::backRequested,
            this, &MainWindow::showChatsPage);
    connect(m_tasksPage, &TasksPage::openChatRequested,
            this, &MainWindow::openChat);
    connect(m_tasksPage, &TasksPage::statusMessage, this,
            [this](const QString &message, int timeout) {
        statusBar()->showMessage(message, timeout);
    });

    connect(m_savedPage, &SavedPage::backRequested,
            this, &MainWindow::showChatsPage);
    connect(m_savedPage, &SavedPage::openChatRequested,
            this, &MainWindow::openChat);
    connect(m_savedPage, &SavedPage::statusMessage, this,
            [this](const QString &message, int timeout) {
        statusBar()->showMessage(message, timeout);
    });

    connect(m_tray, &TrayController::openRequested,
            this, &MainWindow::showAndActivate);
    connect(m_tray, &TrayController::toggleRequested,
            this, &MainWindow::toggleWindow);
    connect(m_tray, &TrayController::quitRequested,
            this, &MainWindow::quitApplication);
    connect(m_tray, &TrayController::autoStartFailed, this,
            [this](const QString &message) {
        statusBar()->showMessage(message, 8000);
        m_tray->notify(QStringLiteral("Автозапуск"), message);
    });

    m_tray->setUserName(QString());
    m_tray->setUnreadCount(0);
    m_tray->show();
}

MainWindow::~MainWindow()
{
    saveUiState();
}

void MainWindow::setupUi()
{
    m_stack = new QStackedWidget(this);
    m_loginPage = new LoginWidget(m_stack);
    m_chatPage = new ChatPage(m_api, m_stack);
    m_tasksPage = new TasksPage(m_api, m_stack);
    m_savedPage = new SavedPage(m_api, m_stack);
    m_stack->addWidget(m_loginPage);
    m_stack->addWidget(m_chatPage);
    m_stack->addWidget(m_tasksPage);
    m_stack->addWidget(m_savedPage);
    m_stack->setCurrentWidget(m_loginPage);
    setCentralWidget(m_stack);
}

void MainWindow::createMenus()
{
    QMenu *fileMenu = menuBar()->addMenu(QStringLiteral("Файл"));

    m_chatsAction = fileMenu->addAction(QStringLiteral("Чаты"));
    m_chatsAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+1")));
    m_chatsAction->setEnabled(false);
    connect(m_chatsAction, &QAction::triggered, this, &MainWindow::showChatsPage);

    m_tasksAction = fileMenu->addAction(QStringLiteral("Задания"));
    m_tasksAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+2")));
    m_tasksAction->setEnabled(false);
    connect(m_tasksAction, &QAction::triggered, this, &MainWindow::showTasksPage);

    m_savedAction = fileMenu->addAction(QStringLiteral("Избранное"));
    m_savedAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+3")));
    m_savedAction->setEnabled(false);
    connect(m_savedAction, &QAction::triggered, this, &MainWindow::showSavedPage);

    fileMenu->addSeparator();

    m_refreshAction = fileMenu->addAction(QStringLiteral("Обновить"));
    m_refreshAction->setShortcut(QKeySequence::Refresh);
    m_refreshAction->setEnabled(false);
    connect(m_refreshAction, &QAction::triggered,
            this, &MainWindow::refreshCurrentPage);

    fileMenu->addSeparator();

    m_logoutAction = fileMenu->addAction(
                QStringLiteral("Выйти из учётной записи"));
    m_logoutAction->setEnabled(false);
    connect(m_logoutAction, &QAction::triggered,
            this, &MainWindow::logoutCurrentUser);

    m_hideToTrayAction = fileMenu->addAction(QStringLiteral("Свернуть в трей"));
    m_hideToTrayAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+W")));
    m_hideToTrayAction->setEnabled(m_tray->isAvailable());
    if (!m_tray->isAvailable()) {
        m_hideToTrayAction->setStatusTip(
                    QStringLiteral("Область уведомлений недоступна."));
    }
    connect(m_hideToTrayAction, &QAction::triggered, this, [this]() {
        if (!m_tray->isAvailable()) {
            statusBar()->showMessage(
                        QStringLiteral("Область уведомлений недоступна — окно не скрыто."),
                        5000);
            return;
        }
        hide();
        showTrayHintOnce();
    });

    fileMenu->addSeparator();
    m_quitAction = fileMenu->addAction(QStringLiteral("Выход"));
    m_quitAction->setShortcut(QKeySequence::Quit);
    connect(m_quitAction, &QAction::triggered,
            this, &MainWindow::quitApplication);

    QMenu *helpMenu = menuBar()->addMenu(QStringLiteral("Справка"));
    QAction *aboutAction = helpMenu->addAction(QStringLiteral("О программе"));
    connect(aboutAction, &QAction::triggered, this, &MainWindow::showAbout);
}

void MainWindow::createStatusBar()
{
    m_userLabel = new QLabel(QStringLiteral("Пользователь"), this);
    m_serverLabel = new QLabel(QStringLiteral("Сервер не выбран"), this);
    m_connectionLabel = new QLabel(QStringLiteral("Не подключено"), this);
    m_userLabel->setTextFormat(Qt::PlainText);
    m_serverLabel->setTextFormat(Qt::PlainText);
    m_connectionLabel->setTextFormat(Qt::PlainText);
    statusBar()->addPermanentWidget(m_userLabel);
    statusBar()->addPermanentWidget(m_serverLabel);
    statusBar()->addPermanentWidget(m_connectionLabel);
    statusBar()->showMessage(QStringLiteral("Вход не выполнен"));
}

void MainWindow::startMinimized()
{
    if (!m_tray->isAvailable()) {
        showAndActivate();
        statusBar()->showMessage(
                    QStringLiteral("Область уведомлений недоступна — окно открыто."), 8000);
        return;
    }
    m_tray->show();
    showTrayHintOnce();
}

void MainWindow::showAndActivate()
{
    if (isMinimized())
        showNormal();
    else if (!isVisible())
        show();

    raise();
    activateWindow();

#ifdef Q_OS_WIN
    const HWND handle = reinterpret_cast<HWND>(winId());
    if (handle)
        SetForegroundWindow(handle);
#endif
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    QSettings settings;
    const bool closeToTray =
            settings.value(QStringLiteral("ui/close_to_tray"), true).toBool();

    if (!m_quitRequested && closeToTray && m_tray->isAvailable()) {
        saveUiState();
        event->ignore();
        hide();
        showTrayHintOnce();
        return;
    }

    saveUiState();
    event->accept();
    if (!m_quitRequested) {
        stopRealtime();
        m_api->logout();
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
    }
}

void MainWindow::handleLoginRequested(const QString &serverUrl,
                                      const QString &username,
                                      const QString &password)
{
    m_pendingServer = serverUrl;
    m_pendingUsername = username;
    m_pendingPassword = password;
    m_pendingNewPassword.clear();
    m_connectionLabel->setText(QStringLiteral("Подключение…"));
    statusBar()->showMessage(QStringLiteral("Подключение к серверу…"));
    m_loginPage->setBusy(true);
    m_api->login(serverUrl, username, password);
}

void MainWindow::handleLoginSucceeded(const QJsonObject &user,
                                      const QJsonObject &server)
{
    Q_UNUSED(server);
    m_user = user;
    m_pendingPassword.clear();
    m_pendingNewPassword.clear();
    m_loggedIn = true;
    m_realtimeBlocked = false;
    m_loginPage->resetForm();
    m_logoutAction->setEnabled(true);
    m_chatsAction->setEnabled(true);
    m_tasksAction->setEnabled(true);
    m_savedAction->setEnabled(true);
    m_refreshAction->setEnabled(true);
    m_connectionLabel->setText(QStringLiteral("Онлайн"));

    m_chatPage->setCurrentUser(user);
    m_tasksPage->start(user);
    m_savedPage->stop();
    m_chatPage->start();
    updateUserUi();

    m_stack->setCurrentWidget(m_chatPage);
    statusBar()->showMessage(QStringLiteral("Вход выполнен."), 4000);

    m_api->fetchUsers(QString(), 100);
    startRealtime();
    showAndActivate();
}

void MainWindow::handleLoginFailed(const QString &message)
{
    m_loginPage->showError(message);
    m_connectionLabel->setText(QStringLiteral("Не подключено"));
    statusBar()->showMessage(QStringLiteral("Не удалось войти."), 5000);
}

void MainWindow::handlePasswordChangeRequired(const QString &message)
{
    m_loginPage->setBusy(false);
    m_loginPage->showInfo(message);
    statusBar()->showMessage(QStringLiteral("Требуется смена временного пароля."), 8000);

    bool ok = false;
    const QString newPassword = QInputDialog::getText(
        this, QStringLiteral("Смена временного пароля"),
        QStringLiteral("Введите новый пароль (не менее 10 символов):"),
        QLineEdit::Password, QString(), &ok);
    if (!ok) {
        m_api->logout();
        m_loginPage->setBusy(false);
        m_pendingPassword.clear();
        return;
    }
    if (newPassword.size() < 10) {
        QMessageBox::warning(this, QStringLiteral("Смена пароля"),
                             QStringLiteral("Пароль должен быть не короче 10 символов."));
        handlePasswordChangeRequired(message);
        return;
    }
    bool confirmed = false;
    const QString repeat = QInputDialog::getText(
        this, QStringLiteral("Смена временного пароля"),
        QStringLiteral("Повторите новый пароль:"),
        QLineEdit::Password, QString(), &confirmed);
    if (!confirmed) {
        m_api->logout();
        m_loginPage->setBusy(false);
        m_pendingPassword.clear();
        return;
    }
    if (repeat != newPassword) {
        QMessageBox::warning(this, QStringLiteral("Смена пароля"),
                             QStringLiteral("Пароли не совпадают."));
        handlePasswordChangeRequired(message);
        return;
    }
    m_pendingNewPassword = newPassword;
    m_loginPage->setBusy(true);
    statusBar()->showMessage(QStringLiteral("Смена пароля…"), 4000);
    m_api->changePassword(m_pendingPassword, newPassword);
}

void MainWindow::handlePasswordChanged()
{
    if (m_pendingNewPassword.isEmpty()) {
        return;
    }
    const QString newPassword = m_pendingNewPassword;
    m_pendingNewPassword.clear();
    m_api->login(m_pendingServer, m_pendingUsername, newPassword);
}

void MainWindow::handlePasswordChangeFailed(const QString &message)
{
    m_loginPage->setBusy(false);
    m_api->logout();
    m_loginPage->showError(message);
    m_connectionLabel->setText(QStringLiteral("Не подключено"));
    statusBar()->showMessage(QStringLiteral("Не удалось сменить пароль."), 8000);
}

void MainWindow::handleSessionRefreshed()
{
    if (!m_loggedIn || m_realtimeBlocked)
        return;
    m_ws->setAccessToken(m_api->accessToken());
    m_ws->open(m_api->accessToken());
    statusBar()->showMessage(QStringLiteral("Сессия обновлена."), 3000);
}

void MainWindow::handleSessionExpired(const QString &message)
{
    endSession(message, false);
}

void MainWindow::handleUsersReceived(const QJsonArray &users)
{
    m_chatPage->setUsers(users);
    m_tasksPage->setUsers(users);
}

void MainWindow::startRealtime()
{
    if (!m_loggedIn || m_realtimeBlocked)
        return;
    m_ws->setServerUrl(m_api->baseUrl().toString());
    m_ws->setTlsConfiguration(m_api->sslConfiguration(),
                              m_api->tlsFingerprint());
    m_ws->open(m_api->accessToken());
}

void MainWindow::stopRealtime()
{
    m_ws->close();
}

void MainWindow::updateUserUi()
{
    const QString displayName = userNameFromJson(m_user);
    const QString username =
            m_user.value(QStringLiteral("username")).toString().trimmed();
    const QString role = m_user.value(QStringLiteral("role")).toString().trimmed();
    QString roleText = role;
    if (role == QLatin1String("admin"))
        roleText = QStringLiteral("администратор");
    else if (role == QLatin1String("manager"))
        roleText = QStringLiteral("руководитель");
    else if (role == QLatin1String("employee"))
        roleText = QStringLiteral("сотрудник");

    QString userText = displayName;
    if (!roleText.isEmpty())
        userText += QStringLiteral(" · ") + roleText;
    m_userLabel->setText(userText);
    QString userToolTip = displayName;
    if (!username.isEmpty())
        userToolTip += QStringLiteral("\nЛогин: %1").arg(username);
    if (!roleText.isEmpty())
        userToolTip += QStringLiteral("\nРоль: %1").arg(roleText);
    m_userLabel->setToolTip(userToolTip);

    const QJsonObject server = m_api->serverInfo();
    const QString serverName = server.value(QStringLiteral("name")).toString().trimmed();
    const QString serverVersion = server.value(QStringLiteral("version")).toString().trimmed();
    QString serverText = serverName.isEmpty() ? QStringLiteral("Сервер") : serverName;
    if (!serverVersion.isEmpty())
        serverText += QStringLiteral(" · %1").arg(serverVersion);
    m_serverLabel->setText(serverText);
    QString serverToolTip;
    const int protocol = server.value(QStringLiteral("protocol")).toInt();
    if (protocol > 0)
        serverToolTip += QStringLiteral("Протокол: %1").arg(protocol);
    m_serverLabel->setToolTip(serverToolTip);

    m_tray->setUserName(displayName);
    setWindowTitle(QStringLiteral("ЛанЧат — %1").arg(displayName));
}

void MainWindow::updateConnectionState(int state)
{
    switch (static_cast<WsClient::State>(state)) {
    case WsClient::State::Online:
        m_connectionLabel->setText(QStringLiteral("Онлайн"));
        break;
    case WsClient::State::Connecting:
        m_connectionLabel->setText(QStringLiteral("Подключение…"));
        break;
    case WsClient::State::Reconnecting:
        m_connectionLabel->setText(QStringLiteral("Переподключение…"));
        break;
    case WsClient::State::Disconnected:
        m_connectionLabel->setText(m_loggedIn
                                   ? QStringLiteral("Обновления отключены")
                                   : QStringLiteral("Не подключено"));
        break;
    }
}

void MainWindow::showChatsPage()
{
    if (!m_loggedIn)
        return;
    m_stack->setCurrentWidget(m_chatPage);
}

void MainWindow::showTasksPage()
{
    if (!m_loggedIn)
        return;
    m_stack->setCurrentWidget(m_tasksPage);
    m_tasksPage->refresh();
}

void MainWindow::showSavedPage()
{
    if (!m_loggedIn)
        return;
    m_stack->setCurrentWidget(m_savedPage);
    m_savedPage->start();
}

void MainWindow::openChat(const QString &chatId)
{
    if (!m_loggedIn || chatId.isEmpty())
        return;
    m_stack->setCurrentWidget(m_chatPage);
    m_chatPage->openChat(chatId);
}

void MainWindow::refreshCurrentPage()
{
    if (!m_loggedIn)
        return;
    if (m_stack->currentWidget() == m_chatPage) {
        m_chatPage->refreshChats();
        m_chatPage->reloadCurrentChat();
    } else if (m_stack->currentWidget() == m_tasksPage)
        m_tasksPage->refresh();
    else if (m_stack->currentWidget() == m_savedPage)
        m_savedPage->refresh();
}

void MainWindow::refreshTasksIfVisible()
{
    if (m_loggedIn && m_stack->currentWidget() == m_tasksPage)
        m_tasksPage->refresh();
}

void MainWindow::showAbout()
{
    QMessageBox::about(
                this,
                QStringLiteral("О программе"),
                QStringLiteral(
                    "ЛанЧат для Windows 7\n"
                    "Версия %1\n"
                    "Qt %2 · MSVC 2019 (v142)\n\n"
                    "Базовый клиент корпоративного мессенджера: вход, чаты, "
                    "текстовые сообщения, вложения, «Избранное» (пересылка без "
                    "защиты), задания, закрепления, трей и уведомления.\n"
                    "RDP-запуск доступен только администратору и использует "
                    "системный mstsc; пароли Windows не хранятся.\n\n"
                    "Ограничения: нет поиска, редактирования сообщений, outbox, "
                    "автообновления и офлайн-кэша. Токены живут только в памяти.\n\n"
                    "Windows 7 не получает обновления безопасности. Клиент "
                    "предназначен только для существующего парка Win7.")
                .arg(QCoreApplication::applicationVersion(),
                     QString::fromLatin1(qVersion())));
}

void MainWindow::toggleWindow()
{
    if (isVisible() && !isMinimized())
        hide();
    else
        showAndActivate();
}

void MainWindow::logoutCurrentUser()
{
    if (!m_loggedIn) {
        m_stack->setCurrentWidget(m_loginPage);
        return;
    }
    endSession(QString(), true);
    m_loginPage->showInfo(QStringLiteral("Вы вышли из учётной записи."));
    statusBar()->showMessage(QStringLiteral("Вы вышли из учётной записи."), 5000);
}

void MainWindow::endSession(const QString &message, bool notifyServer)
{
    Q_UNUSED(notifyServer);
    stopRealtime();
    m_api->logout();

    m_chatPage->stop();
    m_tasksPage->stop();
    m_savedPage->stop();

    m_loggedIn = false;
    m_realtimeBlocked = false;
    m_user = QJsonObject();

    m_logoutAction->setEnabled(false);
    m_chatsAction->setEnabled(false);
    m_tasksAction->setEnabled(false);
    m_savedAction->setEnabled(false);
    m_refreshAction->setEnabled(false);

    m_userLabel->setText(QStringLiteral("Пользователь"));
    m_userLabel->setToolTip(QString());
    m_serverLabel->setText(QStringLiteral("Сервер не выбран"));
    m_serverLabel->setToolTip(QString());
    m_connectionLabel->setText(QStringLiteral("Не подключено"));
    m_tray->setUserName(QString());
    m_tray->setUnreadCount(0);

    setWindowTitle(baseWindowTitle());
    m_stack->setCurrentWidget(m_loginPage);
    m_loginPage->resetForm();
    if (!message.isEmpty())
        m_loginPage->showError(message);
    statusBar()->showMessage(message.isEmpty()
                             ? QStringLiteral("Вход не выполнен")
                             : message, 8000);
    showAndActivate();
}

void MainWindow::quitApplication()
{
    m_quitRequested = true;
    stopRealtime();
    m_api->logout();
    saveUiState();
    m_tray->hide();
    qApp->quit();
}

void MainWindow::updateUnreadBadge(int unread)
{
    m_tray->setUnreadCount(unread);
}

void MainWindow::showTrayHintOnce()
{
    if (!m_tray->isAvailable())
        return;

    QSettings settings;
    if (settings.value(QStringLiteral("ui/tray_hint_shown"), false).toBool())
        return;

    settings.setValue(QStringLiteral("ui/tray_hint_shown"), true);
    settings.sync();
    m_tray->notify(
                QStringLiteral("ЛанЧат"),
                QStringLiteral("Приложение работает в области уведомлений. "
                               "Если иконки не видно, нажмите «^» рядом с часами."));
}

void MainWindow::saveUiState()
{
    QSettings settings;
    settings.setValue(QStringLiteral("ui/geometry"), saveGeometry());
    settings.sync();
}
