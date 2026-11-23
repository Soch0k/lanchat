#include "mainwindow.h"

#include "apiclient.h"
#include "appconfig.h"
#include "loginwidget.h"
#include "traycontroller.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDebug>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPalette>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

MainWindow::MainWindow(AppConfig *config, QWidget *parent)
    : QMainWindow(parent)
    , m_config(config)
    , m_api(new ApiClient(this))
    , m_tray(new TrayController(this))
{
    Q_ASSERT(m_config);

    setWindowTitle(QStringLiteral("LanChat — Modern client"));
    setMinimumSize(820, 520);
    resize(1040, 700);
    setWindowIcon(m_tray->icon());

    m_api->setServerUrl(m_config->serverUrl());
    setupUi();

    connect(m_login, &LoginWidget::loginRequested, this, &MainWindow::onLoginRequested);
    connect(m_login, &LoginWidget::healthRequested, this, &MainWindow::onHealthRequested);
    connect(m_api, &ApiClient::loginSucceeded, this, &MainWindow::onLoginSucceeded);
    connect(m_api, &ApiClient::healthSucceeded, this, &MainWindow::onHealthSucceeded);
    connect(m_api, &ApiClient::meReceived, this, &MainWindow::onMeReceived);
    connect(m_api, &ApiClient::requestFailed, this, &MainWindow::onRequestFailed);

    connect(m_tray, &TrayController::showRequested, this, &MainWindow::showWindow);
    connect(m_tray, &TrayController::quitRequested, this, &MainWindow::quitApplication);
    connect(m_tray, &TrayController::closeToTrayChanged, this, [this](bool enabled) {
        m_config->setCloseToTray(enabled);
    });
    connect(m_tray, &TrayController::autostartChanged, this, [this](bool enabled) {
        if (!m_config->setAutostartEnabled(enabled)) {
            m_tray->setAutostart(m_config->autostartEnabled());
            m_tray->showMessage(
                QStringLiteral("Автозапуск"),
                QStringLiteral("Не удалось изменить автозапуск. "
                               "Проверьте права на запись в настройки системы."),
                QSystemTrayIcon::Warning);
            return;
        }
        m_tray->showMessage(QStringLiteral("Автозапуск"),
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

    m_login = new LoginWidget(m_config->serverUrl(), m_config->lastUsername(), m_stack);
    m_stack->addWidget(m_login);

    m_chatsPage = createChatsPage();
    m_stack->addWidget(m_chatsPage);
    m_stack->setCurrentWidget(m_login);

    auto *fileMenu = menuBar()->addMenu(QStringLiteral("Файл"));
    m_logoutAction = fileMenu->addAction(QStringLiteral("Выйти из учётной записи"));
    m_logoutAction->setEnabled(false);
    connect(m_logoutAction, &QAction::triggered, this, &MainWindow::logoutAccount);

    fileMenu->addSeparator();
    auto *quitAction = fileMenu->addAction(QStringLiteral("Выход"));
    quitAction->setShortcut(QKeySequence::Quit);
    connect(quitAction, &QAction::triggered, this, &MainWindow::quitApplication);

    auto *serverMenu = menuBar()->addMenu(QStringLiteral("Сервер"));
    auto *checkServerAction = serverMenu->addAction(QStringLiteral("Проверить соединение"));
    connect(checkServerAction, &QAction::triggered, this, [this]() {
        if (!m_api->setServerUrl(m_config->serverUrl())) {
            statusBar()->showMessage(
                QStringLiteral("Некорректный адрес сервера в настройках."), 8000);
            return;
        }
        statusBar()->showMessage(QStringLiteral("Проверка соединения с сервером…"), 3000);
        m_api->checkHealth();
    });

    auto *helpMenu = menuBar()->addMenu(QStringLiteral("Справка"));
    auto *aboutAction = helpMenu->addAction(QStringLiteral("О программе"));
    connect(aboutAction, &QAction::triggered, this, &MainWindow::showAbout);

    m_statusLabel = new QLabel(QStringLiteral("Modern client"), this);
    m_statusLabel->setToolTip(QStringLiteral("Qt 6 Widgets · Windows 10/11 и Linux"));
    statusBar()->addWidget(m_statusLabel);

    m_userLabel = new QLabel(QStringLiteral("Вход не выполнен"), this);
    statusBar()->addPermanentWidget(m_userLabel);
}

QWidget *MainWindow::createChatsPage()
{
    auto *page = new QWidget(this);
    page->setObjectName(QStringLiteral("chatsPage"));
    page->setStyleSheet(QStringLiteral(
        "QLabel#chatTitle { font-size: 18px; font-weight: 600; }"));

    auto *layout = new QHBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *splitter = new QSplitter(Qt::Horizontal, page);

    auto *sidebar = new QWidget(splitter);
    sidebar->setMinimumWidth(240);
    sidebar->setMaximumWidth(340);
    auto *sidebarLayout = new QVBoxLayout(sidebar);
    sidebarLayout->setContentsMargins(12, 12, 12, 12);
    sidebarLayout->setSpacing(8);

    auto *chatsHeading = new QLabel(QStringLiteral("Чаты"), sidebar);
    chatsHeading->setObjectName(QStringLiteral("chatTitle"));
    sidebarLayout->addWidget(chatsHeading);

    m_chatList = new QListWidget(sidebar);
    m_chatList->setAlternatingRowColors(true);
    m_chatList->addItem(QStringLiteral("Общий чат"));
    m_chatList->addItem(QStringLiteral("Разработка"));
    m_chatList->addItem(QStringLiteral("Избранное (пересылка)"));
    sidebarLayout->addWidget(m_chatList, 1);

    auto *hint = new QLabel(
        QStringLiteral("Заглушка. Реальный список чатов и сообщений появится "
                       "после подключения API и WebSocket."),
        sidebar);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: palette(mid); font-size: 11px;"));
    sidebarLayout->addWidget(hint);

    auto *content = new QWidget(splitter);
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(20, 16, 20, 16);
    contentLayout->setSpacing(10);

    m_chatTitle = new QLabel(QStringLiteral("Чат не выбран"), content);
    m_chatTitle->setObjectName(QStringLiteral("chatTitle"));
    contentLayout->addWidget(m_chatTitle);

    m_chatPlaceholder = new QLabel(
        QStringLiteral("Выберите чат в списке слева.\n\n"
                       "Это скелет клиента: лента сообщений, composer, файлы "
                       "и синхронизация будут добавлены на следующих этапах."),
        content);
    m_chatPlaceholder->setAlignment(Qt::AlignCenter);
    m_chatPlaceholder->setWordWrap(true);
    m_chatPlaceholder->setTextInteractionFlags(Qt::TextSelectableByMouse);
    contentLayout->addWidget(m_chatPlaceholder, 1);

    splitter->addWidget(sidebar);
    splitter->addWidget(content);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({280, 760});
    layout->addWidget(splitter);

    connect(m_chatList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0) {
            m_chatTitle->setText(QStringLiteral("Чат не выбран"));
            m_chatPlaceholder->setText(QStringLiteral("Выберите чат в списке слева."));
            return;
        }

        const QString chatName = m_chatList->item(row)->text();
        m_chatTitle->setText(chatName);
        m_chatPlaceholder->setText(
            QStringLiteral("Заглушка чата «%1».\n\n"
                           "Лента сообщений и отправка появятся после подключения API.")
                .arg(chatName));
    });
    m_chatList->setCurrentRow(0);

    return page;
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

    if (m_loggedIn) {
        m_api->logout();
    }
    m_quitRequested = true;
    QMainWindow::closeEvent(event);
}

void MainWindow::onLoginRequested(const QString &serverUrl, const QString &username,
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

void MainWindow::onLoginSucceeded(const QJsonObject &user, const QJsonObject &server)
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

    updateUserStatus(user);
    m_stack->setCurrentWidget(m_chatsPage);
    m_logoutAction->setEnabled(true);
    m_statusLabel->setText(QStringLiteral("Modern client"));
    m_chatList->setCurrentRow(0);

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

void MainWindow::onRequestFailed(const QString &operation, const QString &message)
{
    if (operation == QStringLiteral("health")) {
        m_login->setBusy(false);
        if (m_loggedIn) {
            statusBar()->showMessage(QStringLiteral("Ошибка проверки сервера: ") + message,
                                     10000);
        } else {
            m_login->showError(QStringLiteral("Не удалось проверить сервер: ") + message);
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

    statusBar()->showMessage(QStringLiteral("Ошибка: ") + message, 10000);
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
    if (m_loggedIn) {
        m_api->logout();
    }
    m_loggedIn = false;
    m_serverName.clear();

    m_login->setBusy(false);
    m_login->setServerUrl(m_config->serverUrl());
    m_login->setUsername(m_config->lastUsername());
    m_login->clearPassword();
    m_login->clearStatus();
    m_login->showInfo(QStringLiteral("Вы вышли из учётной записи."));

    m_stack->setCurrentWidget(m_login);
    m_logoutAction->setEnabled(false);
    m_userLabel->setText(QStringLiteral("Вход не выполнен"));
    m_userLabel->setToolTip(QString());
    m_statusLabel->setText(QStringLiteral("Modern client"));
    m_chatList->setCurrentRow(-1);
    m_chatTitle->setText(QStringLiteral("Чат не выбран"));
    m_chatPlaceholder->setText(QStringLiteral("Выберите чат в списке слева."));
}

void MainWindow::quitApplication()
{
    m_quitRequested = true;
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
            "<p>Сейчас реализованы вход через REST API, трей, single instance "
            "и настройки. Чаты, сообщения и файлы — следующие шаги.</p>")
            .arg(QCoreApplication::applicationVersion(), QString::fromLatin1(qVersion())));
}
