#include "mainwindow.h"

#include "apiclient.h"
#include "appconfig.h"
#include "cache.h"
#include "chatpage.h"
#include "loginwidget.h"
#include "traycontroller.h"
#include "wsclient.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDebug>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QStackedWidget>
#include <QStatusBar>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QWidget>

MainWindow::MainWindow(AppConfig *config, QWidget *parent)
    : QMainWindow(parent)
    , m_config(config)
    , m_api(new ApiClient(this))
    , m_cache(new Cache(this))
    , m_ws(new WsClient(this))
    , m_tray(new TrayController(this))
{
    Q_ASSERT(m_config);

    if (!m_cache->open()) {
        qWarning() << "Локальный кэш недоступен:" << m_cache->lastError();
    }

    setWindowTitle(QStringLiteral("LanChat — Modern client"));
    setMinimumSize(900, 560);
    resize(1120, 740);
    setWindowIcon(m_tray->icon());

    m_api->setServerUrl(m_config->serverUrl());
    setupUi();

    connect(m_login, &LoginWidget::loginRequested, this,
            &MainWindow::onLoginRequested);
    connect(m_login, &LoginWidget::healthRequested, this,
            &MainWindow::onHealthRequested);
    connect(m_api, &ApiClient::loginSucceeded, this,
            &MainWindow::onLoginSucceeded);
    connect(m_api, &ApiClient::healthSucceeded, this,
            &MainWindow::onHealthSucceeded);
    connect(m_api, &ApiClient::meReceived, this, &MainWindow::onMeReceived);
    connect(m_api, &ApiClient::requestFailed, this,
            &MainWindow::onRequestFailed);

    connect(m_chatPage, &ChatPage::logoutRequested, this,
            [this](const QString &reason) { endSession(reason, false); });
    connect(m_chatPage, &ChatPage::statusMessage, this,
            [this](const QString &message, int timeoutMs) {
                statusBar()->showMessage(message, timeoutMs);
            });
    connect(m_chatPage, &ChatPage::connectionStateChanged, this,
            [this](const QString &text) {
                m_statusLabel->setText(text);
                m_statusLabel->setToolTip(text);
            });

    connect(m_tray, &TrayController::showRequested, this,
            &MainWindow::showWindow);
    connect(m_tray, &TrayController::quitRequested, this,
            &MainWindow::quitApplication);
    connect(m_tray, &TrayController::closeToTrayChanged, this,
            [this](bool enabled) { m_config->setCloseToTray(enabled); });
    connect(m_tray, &TrayController::autostartChanged, this,
            [this](bool enabled) {
                if (!m_config->setAutostartEnabled(enabled)) {
                    m_tray->setAutostart(m_config->autostartEnabled());
                    m_tray->showMessage(
                        QStringLiteral("Автозапуск"),
                        QStringLiteral("Не удалось изменить автозапуск. "
                                       "Проверьте права на запись в настройки системы."),
                        QSystemTrayIcon::Warning);
                    return;
                }
                m_tray->showMessage(
                    QStringLiteral("Автозапуск"),
                    enabled ? QStringLiteral("Автозапуск включён.")
                            : QStringLiteral("Автозапуск отключён."));
            });

    m_tray->setCloseToTray(m_config->closeToTray());
    m_tray->setAutostart(m_config->autostartEnabled());
    m_tray->show();

    if (m_config->closeToTray() && !m_tray->isAvailable()) {
        qWarning() << "Системный трей недоступен: закрытие окна завершит приложение.";
    }
}

void MainWindow::setupUi()
{
    m_stack = new QStackedWidget(this);
    setCentralWidget(m_stack);

    m_login = new LoginWidget(m_config->serverUrl(), m_config->lastUsername(),
                              m_stack);
    m_stack->addWidget(m_login);

    m_chatPage = new ChatPage(m_api, m_cache, m_ws, m_stack);
    m_stack->addWidget(m_chatPage);
    m_stack->setCurrentWidget(m_login);

    auto *fileMenu = menuBar()->addMenu(QStringLiteral("Файл"));
    m_logoutAction = fileMenu->addAction(
        QStringLiteral("Выйти из учётной записи"));
    m_logoutAction->setEnabled(false);
    connect(m_logoutAction, &QAction::triggered, this,
            &MainWindow::logoutAccount);

    fileMenu->addSeparator();
    auto *quitAction = fileMenu->addAction(QStringLiteral("Выход"));
    quitAction->setShortcut(QKeySequence::Quit);
    connect(quitAction, &QAction::triggered, this,
            &MainWindow::quitApplication);

    auto *chatsMenu = menuBar()->addMenu(QStringLiteral("Чаты"));
    m_newChatAction = chatsMenu->addAction(QStringLiteral("Новый чат…"));
    m_newChatAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+N")));
    m_newChatAction->setEnabled(false);
    connect(m_newChatAction, &QAction::triggered, this, [this]() {
        m_chatPage->createNewChat();
    });

    m_refreshAction = chatsMenu->addAction(QStringLiteral("Обновить"));
    m_refreshAction->setShortcut(QKeySequence::Refresh);
    m_refreshAction->setEnabled(false);
    connect(m_refreshAction, &QAction::triggered, this, [this]() {
        m_chatPage->refresh();
    });

    auto *serverMenu = menuBar()->addMenu(QStringLiteral("Сервер"));
    auto *checkServerAction =
        serverMenu->addAction(QStringLiteral("Проверить соединение"));
    connect(checkServerAction, &QAction::triggered, this, [this]() {
        if (!m_api->setServerUrl(m_config->serverUrl())) {
            statusBar()->showMessage(
                QStringLiteral("Некорректный адрес сервера в настройках."), 8000);
            return;
        }
        statusBar()->showMessage(
            QStringLiteral("Проверка соединения с сервером…"), 3000);
        m_api->checkHealth();
    });

    auto *helpMenu = menuBar()->addMenu(QStringLiteral("Справка"));
    auto *aboutAction = helpMenu->addAction(QStringLiteral("О программе"));
    connect(aboutAction, &QAction::triggered, this, &MainWindow::showAbout);

    m_statusLabel = new QLabel(QStringLiteral("Не в сети"), this);
    m_statusLabel->setToolTip(
        QStringLiteral("Qt 6 Widgets · Windows 10/11 и Linux"));
    statusBar()->addWidget(m_statusLabel);

    m_userLabel = new QLabel(QStringLiteral("Вход не выполнен"), this);
    statusBar()->addPermanentWidget(m_userLabel);
}

void MainWindow::showWindow()
{
    if (m_quitRequested) {
        return;
    }

    if (isMinimized()) {
        setWindowState(windowState() & ~Qt::WindowMinimized);
    }
    show();
    raise();
    activateWindow();
}

void MainWindow::showTrayStartupHint()
{
    QTimer::singleShot(800, this, [this]() {
        m_tray->showMessage(
            QStringLiteral("LanChat"),
            QStringLiteral("Приложение запущено в трее. Нажмите на значок, "
                           "чтобы открыть окно."));
    });
}

bool MainWindow::trayAvailable() const
{
    return m_tray->isAvailable();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_quitRequested) {
        QMainWindow::closeEvent(event);
        return;
    }

    if (m_config->closeToTray() && m_tray->isAvailable()) {
        hide();
        event->ignore();
        if (!m_trayMessageShown) {
            m_tray->showMessage(
                QStringLiteral("LanChat"),
                QStringLiteral("Приложение свёрнуто в трей. Для завершения "
                               "выберите «Выход» в меню значка."));
            m_trayMessageShown = true;
        }
        return;
    }

    m_chatPage->stop();
    if (m_loggedIn) {
        m_api->logout();
    }
    m_quitRequested = true;
    QMainWindow::closeEvent(event);
}

void MainWindow::onLoginRequested(const QString &serverUrl,
                                  const QString &username,
                                  const QString &password)
{
    m_login->clearStatus();

    if (!m_api->setServerUrl(serverUrl)) {
        m_login->setBusy(false);
        m_login->showError(
            QStringLiteral("Некорректный адрес сервера. Пример: http://127.0.0.1:8080"));
        return;
    }

    m_config->setServerUrl(m_api->serverUrl());
    m_config->setLastUsername(username);

    m_login->setBusy(true);
    m_login->showInfo(QStringLiteral("Подключение к серверу…"));
    m_api->login(username, password);
}

void MainWindow::onHealthRequested(const QString &serverUrl)
{
    if (!m_api->setServerUrl(serverUrl)) {
        m_login->setBusy(false);
        m_login->showError(
            QStringLiteral("Некорректный адрес сервера. Пример: http://127.0.0.1:8080"));
        return;
    }

    m_config->setServerUrl(m_api->serverUrl());
    m_login->setBusy(true);
    m_login->showInfo(QStringLiteral("Проверка сервера…"));
    m_api->checkHealth();
}

void MainWindow::onLoginSucceeded(const QJsonObject &user,
                                  const QJsonObject &server)
{
    m_login->setBusy(false);
    m_login->clearPassword();
    m_login->clearStatus();
    m_login->setServerUrl(m_api->serverUrl());

    m_loggedIn = true;
    m_serverName = server.value(QStringLiteral("name")).toString();

    const QString username = user.value(QStringLiteral("username")).toString();
    if (!username.isEmpty()) {
        m_config->setLastUsername(username);
    }

    const QString serverUrl = m_api->serverUrl();
    const QString cacheServerUrl = m_config->cacheServerUrl();
    const QString userId = user.value(QStringLiteral("id")).toString();
    const QString cacheUserId = m_config->cacheUserId();
    const bool serverChanged = !cacheServerUrl.isEmpty()
        && cacheServerUrl != serverUrl;
    const bool userChanged = !cacheUserId.isEmpty() && !userId.isEmpty()
        && cacheUserId != userId;
    if (serverChanged || userChanged) {
        m_cache->clearAll();
        qInfo() << "Сменился сервер или пользователь: локальный кэш чатов очищен.";
    }
    m_config->setCacheServerUrl(serverUrl);
    if (!userId.isEmpty()) {
        m_config->setCacheUserId(userId);
    }

    updateUserStatus(user);
    m_stack->setCurrentWidget(m_chatPage);
    m_logoutAction->setEnabled(true);
    m_newChatAction->setEnabled(true);
    m_refreshAction->setEnabled(true);
    m_statusLabel->setText(QStringLiteral("Подключение…"));
    m_chatPage->start(user);

    if (server.value(QStringLiteral("protocol")).toInt(1) != 2) {
        qWarning() << "Сервер сообщил другую версию протокола:"
                   << server.value(QStringLiteral("protocol"));
    }
}

void MainWindow::onHealthSucceeded(const QJsonObject &info)
{
    m_login->setBusy(false);

    const QJsonObject nestedServer = info.value(QStringLiteral("server")).toObject();
    QString name = info.value(QStringLiteral("name")).toString();
    if (name.isEmpty()) {
        name = nestedServer.value(QStringLiteral("name")).toString();
    }
    QString version = info.value(QStringLiteral("version")).toString();
    if (version.isEmpty()) {
        version = nestedServer.value(QStringLiteral("version")).toString();
    }

    QString text = QStringLiteral("Сервер доступен");
    if (!name.isEmpty()) {
        text += QStringLiteral(": ") + name;
    }
    if (!version.isEmpty()) {
        text += QStringLiteral(" (версия ") + version + QLatin1Char(')');
    }
    text += QLatin1Char('.');

    if (m_loggedIn) {
        statusBar()->showMessage(text, 8000);
    } else {
        m_login->showInfo(text);
    }
}

void MainWindow::onMeReceived(const QJsonObject &user)
{
    if (m_loggedIn) {
        updateUserStatus(user);
    }
}

void MainWindow::onRequestFailed(const QString &operation,
                                 const QString &message)
{
    if (operation == QStringLiteral("health")) {
        m_login->setBusy(false);
        if (m_loggedIn) {
            statusBar()->showMessage(
                QStringLiteral("Ошибка проверки сервера: ") + message, 10000);
        } else {
            m_login->showError(QStringLiteral("Не удалось проверить сервер: ")
                               + message);
        }
        return;
    }

    if (operation == QStringLiteral("login")) {
        m_login->setBusy(false);
        m_login->showError(message);
        return;
    }

    if (operation == QStringLiteral("logout")) {
        // Локальная сессия уже очищена, серверная ошибка не должна мешать.
        qWarning() << "Не удалось завершить сессию на сервере:" << message;
        return;
    }

    if (operation == QStringLiteral("me")) {
        if (!m_loggedIn) {
            return;
        }
    }

    // Ошибки чатов/сообщений показывает ChatPage, чтобы не дублировать текст.
    qWarning() << "Ошибка запроса" << operation << ":" << message;
}

void MainWindow::updateUserStatus(const QJsonObject &user)
{
    const QString displayName = userDisplayName(user);
    m_userLabel->setText(displayName);

    QString tooltip = displayName + QStringLiteral(" · ") + m_api->serverUrl();
    if (!m_serverName.isEmpty()) {
        tooltip = m_serverName + QStringLiteral(" · ") + tooltip;
    }
    m_userLabel->setToolTip(tooltip);
}

QString MainWindow::userDisplayName(const QJsonObject &user) const
{
    QString displayName = user.value(QStringLiteral("full_name")).toString().trimmed();
    if (displayName.isEmpty()) {
        displayName = user.value(QStringLiteral("username")).toString().trimmed();
    }
    if (displayName.isEmpty()) {
        displayName = QStringLiteral("Пользователь");
    }

    const QString role = user.value(QStringLiteral("role")).toString();
    if (role == QStringLiteral("admin")) {
        displayName += QStringLiteral(" (администратор)");
    } else if (role == QStringLiteral("manager")) {
        displayName += QStringLiteral(" (руководитель)");
    }
    return displayName;
}

void MainWindow::logoutAccount()
{
    endSession(QString(), true);
}

void MainWindow::endSession(const QString &reason, bool notifyServer)
{
    if (m_loggedIn && notifyServer) {
        m_api->logout();
    } else {
        m_api->clearSession();
    }

    m_chatPage->stop();
    m_loggedIn = false;
    m_serverName.clear();

    m_login->setBusy(false);
    m_login->setServerUrl(m_config->serverUrl());
    m_login->setUsername(m_config->lastUsername());
    m_login->clearPassword();
    m_login->clearStatus();
    if (!reason.isEmpty()) {
        m_login->showInfo(reason);
    } else {
        m_login->showInfo(QStringLiteral("Вы вышли из учётной записи."));
    }

    m_stack->setCurrentWidget(m_login);
    m_logoutAction->setEnabled(false);
    m_newChatAction->setEnabled(false);
    m_refreshAction->setEnabled(false);
    m_userLabel->setText(QStringLiteral("Вход не выполнен"));
    m_userLabel->setToolTip(QString());
    m_statusLabel->setText(QStringLiteral("Не в сети"));
    statusBar()->clearMessage();
}

void MainWindow::quitApplication()
{
    m_quitRequested = true;
    m_chatPage->stop();
    if (m_loggedIn) {
        m_api->logout();
    }
    QCoreApplication::quit();
}

void MainWindow::showAbout()
{
    QMessageBox::about(
        this,
        QStringLiteral("О программе"),
        QStringLiteral(
            "<h3>LanChat — Modern client</h3>"
            "<p>Версия %1, Qt %2.</p>"
            "<p>Клиент для Windows 10/11 и Linux. Windows 7 поддерживается "
            "отдельным legacy-клиентом.</p>"
            "<p>Текстовые чаты: REST API, WebSocket-события, SQLite-кэш "
            "истории и очередь отправки. Файлы, задания, RDP и QR-пейринг — "
            "следующие этапы.</p>")
            .arg(QCoreApplication::applicationVersion(),
                 QString::fromLatin1(qVersion())));
}
