#include "mainwindow.h"

#include "apiclient.h"
#include "loginwidget.h"
#include "traycontroller.h"

#include <QAction>
#include <QAbstractItemView>
#include <QApplication>
#include <QByteArray>
#include <QCloseEvent>
#include <QColor>
#include <QCoreApplication>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonValue>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QScreen>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStringList>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#  include <windows.h>
#endif

namespace {
const int kChatIdRole = Qt::UserRole;
const int kChatTitleRole = Qt::UserRole + 1;

QString baseWindowTitle()
{
    return QStringLiteral("ЛанЧат — Windows 7");
}
} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_api(new ApiClient(this))
    , m_tray(new TrayController(this))
    , m_stack(nullptr)
    , m_loginPage(nullptr)
    , m_chatPage(nullptr)
    , m_chatList(nullptr)
    , m_chatHeading(nullptr)
    , m_chatDetails(nullptr)
    , m_userLabel(nullptr)
    , m_serverLabel(nullptr)
    , m_connectionLabel(nullptr)
    , m_logoutAction(nullptr)
    , m_hideToTrayAction(nullptr)
    , m_chats()
    , m_quitRequested(false)
{
    setWindowTitle(baseWindowTitle());
    setWindowIcon(TrayController::applicationIcon());
    setMinimumSize(720, 500);
    resize(960, 640);

    QSettings settings;
    const QByteArray geometry = settings.value(QStringLiteral("ui/geometry")).toByteArray();
    if (!geometry.isEmpty()) {
        restoreGeometry(geometry);
    } else if (QScreen *screen = QApplication::primaryScreen()) {
        // Windows 7 at 125%/150% DPI has a small logical desktop. Do not
        // open a window that is wider than the available screen on first run.
        const QSize available = screen->availableGeometry().size();
        resize(qMin(960, available.width() - 40),
               qMin(640, available.height() - 40));
    }

    m_stack = new QStackedWidget(this);
    m_loginPage = new LoginWidget(m_stack);
    m_chatPage = createChatPage();
    m_stack->addWidget(m_loginPage);
    m_stack->addWidget(m_chatPage);
    setCentralWidget(m_stack);
    m_stack->setCurrentWidget(m_loginPage);

    createMenus();

    m_connectionLabel = new QLabel(QStringLiteral("Не подключено"), this);
    statusBar()->addPermanentWidget(m_connectionLabel);
    statusBar()->showMessage(QStringLiteral("Вход не выполнен"));

    connect(m_loginPage, &LoginWidget::loginRequested,
            this, &MainWindow::handleLoginRequested);
    connect(m_api, &ApiClient::loginSucceeded,
            this, &MainWindow::handleLoginSucceeded);
    connect(m_api, &ApiClient::loginFailed,
            this, &MainWindow::handleLoginFailed);
    connect(m_api, &ApiClient::chatsReceived,
            this, &MainWindow::handleChatsReceived);
    connect(m_api, &ApiClient::chatsFailed,
            this, &MainWindow::handleChatsFailed);
    connect(m_api, &ApiClient::authenticationLost,
            this, &MainWindow::handleAuthenticationLost);
    connect(m_chatList, &QListWidget::currentItemChanged,
            this, &MainWindow::handleChatSelection);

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
    if (!m_quitRequested)
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
}

void MainWindow::handleLoginRequested(const QString &serverUrl,
                                      const QString &username,
                                      const QString &password)
{
    m_connectionLabel->setText(QStringLiteral("Подключение…"));
    statusBar()->showMessage(QStringLiteral("Подключение к серверу…"));
    m_api->login(serverUrl, username, password);
}

void MainWindow::handleLoginSucceeded(const QJsonObject &user, const QJsonObject &server)
{
    Q_UNUSED(user);
    Q_UNUSED(server);

    m_loginPage->resetForm();
    m_logoutAction->setEnabled(true);
    m_connectionLabel->setText(QStringLiteral("Подключено"));
    m_chatList->clear();
    m_chats = QJsonArray();
    m_chatHeading->setText(QStringLiteral("Чаты"));
    m_chatDetails->setText(QStringLiteral("Загрузка списка чатов…"));
    updateUserUi();
    m_stack->setCurrentWidget(m_chatPage);
    statusBar()->showMessage(QStringLiteral("Вход выполнен."), 4000);
    m_api->fetchChats();
    showAndActivate();
}

void MainWindow::handleLoginFailed(const QString &message)
{
    m_loginPage->showError(message);
    m_connectionLabel->setText(QStringLiteral("Не подключено"));
    statusBar()->showMessage(QStringLiteral("Не удалось войти."), 5000);
}

void MainWindow::handleChatsReceived(const QJsonArray &chats)
{
    if (!m_api->isAuthenticated() || m_stack->currentWidget() != m_chatPage)
        return;

    m_chats = chats;
    m_chatList->clear();

    for (const QJsonValue &value : chats) {
        const QJsonObject chat = value.toObject();
        const QString title = chatTitle(chat);
        const int unread = chatUnread(chat);

        QString text = title;
        if (unread > 0)
            text += QStringLiteral("  (%1)").arg(unread);

        QListWidgetItem *item = new QListWidgetItem(text, m_chatList);
        item->setData(kChatIdRole, chat.value(QStringLiteral("id")).toString());
        item->setData(kChatTitleRole, title);
        item->setToolTip(Qt::convertFromPlainText(chatSubtitle(chat)));
        if (unread > 0) {
            QFont font = item->font();
            font.setBold(true);
            item->setFont(font);
        }
    }

    if (chats.isEmpty()) {
        QListWidgetItem *emptyItem =
                new QListWidgetItem(QStringLiteral("Пока нет чатов"), m_chatList);
        emptyItem->setFlags(Qt::NoItemFlags);
        emptyItem->setForeground(QColor(QStringLiteral("#7b8b9a")));
        m_chatHeading->setText(QStringLiteral("Чаты"));
        m_chatDetails->setText(
                    QStringLiteral("На сервере пока нет доступных чатов.\n\n"
                                   "Список обновится после повторного входа."));
    } else {
        m_chatHeading->setText(QStringLiteral("Чаты"));
        m_chatDetails->setText(
                    QStringLiteral("Выберите чат в списке слева.\n\n"
                                   "В этой сборке доступен только список чатов: "
                                   "история и отправка сообщений не входят в текущий объём."));
    }

    updateUnreadBadge();
    statusBar()->showMessage(
                QStringLiteral("Загружено чатов: %1").arg(chats.size()), 4000);
}

void MainWindow::handleChatsFailed(const QString &message)
{
    if (!m_api->isAuthenticated() || m_stack->currentWidget() != m_chatPage)
        return;

    m_chatDetails->setText(
                QStringLiteral("Не удалось загрузить список чатов.\n\n%1").arg(message));
    statusBar()->showMessage(QStringLiteral("Ошибка загрузки чатов."), 6000);
}

void MainWindow::handleAuthenticationLost(const QString &message)
{
    m_api->logout();
    m_chatList->clear();
    m_chats = QJsonArray();
    m_chatHeading->setText(QStringLiteral("Чаты"));
    m_chatDetails->setText(QStringLiteral("Войдите, чтобы загрузить чаты."));
    m_userLabel->setText(QStringLiteral("Пользователь"));
    m_serverLabel->setText(QStringLiteral("Сервер не выбран"));
    m_connectionLabel->setText(QStringLiteral("Сессия завершена"));
    m_logoutAction->setEnabled(false);
    m_tray->setUserName(QString());
    m_tray->setUnreadCount(0);
    setWindowTitle(baseWindowTitle());
    m_stack->setCurrentWidget(m_loginPage);
    m_loginPage->resetForm();
    m_loginPage->showError(message);
    statusBar()->showMessage(QStringLiteral("Сессия завершена. Войдите снова."), 6000);
    showAndActivate();
}

void MainWindow::handleChatSelection(QListWidgetItem *current,
                                     QListWidgetItem *previous)
{
    Q_UNUSED(previous);

    if (!current || current->data(kChatIdRole).toString().isEmpty()) {
        m_chatHeading->setText(QStringLiteral("Чаты"));
        m_chatDetails->setText(
                    m_chats.isEmpty()
                    ? QStringLiteral("Нет доступных чатов.")
                    : QStringLiteral("Выберите чат в списке слева."));
        return;
    }

    const QString title = current->data(kChatTitleRole).toString();
    m_chatHeading->setText(title);
    m_chatDetails->setText(
                QStringLiteral("Чат «%1».\n\n"
                               "История сообщений и отправка файлов в эту сборку "
                               "не входят. Сервер и протокол общие с современным "
                               "клиентом.").arg(title));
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
    if (!m_api->isAuthenticated()) {
        m_stack->setCurrentWidget(m_loginPage);
        return;
    }

    m_api->logout();
    m_chatList->clear();
    m_chats = QJsonArray();
    m_chatHeading->setText(QStringLiteral("Чаты"));
    m_chatDetails->setText(QStringLiteral("Войдите, чтобы загрузить чаты."));
    m_userLabel->setText(QStringLiteral("Пользователь"));
    m_serverLabel->setText(QStringLiteral("Сервер не выбран"));
    m_connectionLabel->setText(QStringLiteral("Не подключено"));
    m_logoutAction->setEnabled(false);
    m_tray->setUserName(QString());
    m_tray->setUnreadCount(0);
    setWindowTitle(baseWindowTitle());
    m_stack->setCurrentWidget(m_loginPage);
    m_loginPage->resetForm();
    showAndActivate();
    statusBar()->showMessage(QStringLiteral("Вы вышли из учётной записи."), 5000);
}

void MainWindow::quitApplication()
{
    m_quitRequested = true;
    saveUiState();
    m_tray->hide();
    qApp->quit();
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
                    "Базовый клиент корпоративного мессенджера.\n"
                    "Доступно: вход, список чатов, трей, автозапуск, уведомления.\n"
                    "Отправка сообщений, файлы, задания и современные функции "
                    "в эту сборку не входят.\n\n"
                    "Windows 7 не получает обновления безопасности. "
                    "Клиент предназначен только для существующего парка Win7.")
                .arg(QCoreApplication::applicationVersion(),
                     QString::fromLatin1(qVersion())));
}

QWidget *MainWindow::createChatPage()
{
    QWidget *page = new QWidget(this);
    page->setObjectName(QStringLiteral("chatPage"));
    page->setStyleSheet(QStringLiteral(
        "QWidget#chatPage { background-color: #ffffff; }"
        "QFrame#chatHeader { background-color: #1f3b57; }"
        "QLabel#chatBrand { color: #ffffff; font-size: 14pt; font-weight: 600; }"
        "QLabel#chatMode { color: #a9c6df; padding-left: 8px; }"
        "QLabel#chatUser { color: #ffffff; font-weight: 600; }"
        "QLabel#chatServer { color: #c9dcec; }"
        "QFrame#chatSidebar {"
        "  background-color: #f4f7fa;"
        "  border-right: 1px solid #d9e1e9;"
        "}"
        "QLabel#chatSectionTitle {"
        "  color: #40576c;"
        "  font-weight: 600;"
        "  padding: 12px 14px 8px 14px;"
        "}"
        "QListWidget#chatList {"
        "  background-color: transparent;"
        "  border: none;"
        "}"
        "QListWidget#chatList::item {"
        "  padding: 10px 14px;"
        "  border-bottom: 1px solid #e1e7ee;"
        "  color: #22313f;"
        "}"
        "QListWidget#chatList::item:selected {"
        "  background-color: #d7e7f5;"
        "  color: #14283c;"
        "}"
        "QFrame#chatPlaceholder { background-color: #ffffff; }"
        "QLabel#chatHeading { color: #1f3b57; font-size: 16pt; font-weight: 600; }"
        "QLabel#chatDetails { color: #506272; font-size: 10pt; }"
        "QLabel#skeletonNote {"
        "  color: #667786;"
        "  background-color: #f4f7fa;"
        "  border: 1px solid #dfe6ed;"
        "  border-radius: 4px;"
        "  padding: 10px;"
        "}"
        "QSplitter::handle { background-color: #d9e1e9; }"));

    QVBoxLayout *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(0);

    QFrame *header = new QFrame(page);
    header->setObjectName(QStringLiteral("chatHeader"));
    QHBoxLayout *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(16, 10, 16, 10);
    headerLayout->setSpacing(10);

    QLabel *brand = new QLabel(QStringLiteral("ЛанЧат"), header);
    brand->setObjectName(QStringLiteral("chatBrand"));
    QLabel *mode = new QLabel(QStringLiteral("Windows 7 · базовая версия"), header);
    mode->setObjectName(QStringLiteral("chatMode"));
    m_userLabel = new QLabel(QStringLiteral("Пользователь"), header);
    m_userLabel->setObjectName(QStringLiteral("chatUser"));
    m_userLabel->setTextFormat(Qt::PlainText);
    m_serverLabel = new QLabel(QStringLiteral("Сервер не выбран"), header);
    m_serverLabel->setObjectName(QStringLiteral("chatServer"));
    m_serverLabel->setTextFormat(Qt::PlainText);

    headerLayout->addWidget(brand);
    headerLayout->addWidget(mode);
    headerLayout->addStretch(1);
    headerLayout->addWidget(m_serverLabel);
    headerLayout->addSpacing(8);
    headerLayout->addWidget(m_userLabel);
    pageLayout->addWidget(header);

    QSplitter *splitter = new QSplitter(Qt::Horizontal, page);
    splitter->setChildrenCollapsible(false);

    QFrame *sidebar = new QFrame();
    sidebar->setObjectName(QStringLiteral("chatSidebar"));
    QVBoxLayout *sidebarLayout = new QVBoxLayout(sidebar);
    sidebarLayout->setContentsMargins(0, 0, 0, 0);
    sidebarLayout->setSpacing(0);

    QLabel *chatsTitle = new QLabel(QStringLiteral("Чаты"), sidebar);
    chatsTitle->setObjectName(QStringLiteral("chatSectionTitle"));

    m_chatList = new QListWidget(sidebar);
    m_chatList->setObjectName(QStringLiteral("chatList"));
    m_chatList->setFrameShape(QFrame::NoFrame);
    m_chatList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_chatList->setUniformItemSizes(true);
    m_chatList->setWordWrap(false);
    m_chatList->setTextElideMode(Qt::ElideRight);
    m_chatList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    sidebarLayout->addWidget(chatsTitle);
    sidebarLayout->addWidget(m_chatList, 1);

    QFrame *placeholder = new QFrame();
    placeholder->setObjectName(QStringLiteral("chatPlaceholder"));
    QVBoxLayout *placeholderLayout = new QVBoxLayout(placeholder);
    placeholderLayout->setContentsMargins(28, 24, 28, 24);
    placeholderLayout->setSpacing(12);

    m_chatHeading = new QLabel(QStringLiteral("Чаты"), placeholder);
    m_chatHeading->setObjectName(QStringLiteral("chatHeading"));
    m_chatHeading->setTextFormat(Qt::PlainText);
    m_chatDetails = new QLabel(
                QStringLiteral("Выберите чат в списке слева.\n\n"
                               "В этой сборке доступен только список чатов."),
                placeholder);
    m_chatDetails->setObjectName(QStringLiteral("chatDetails"));
    m_chatDetails->setTextFormat(Qt::PlainText);
    m_chatDetails->setWordWrap(true);
    m_chatDetails->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_chatDetails->setTextInteractionFlags(Qt::TextSelectableByMouse);

    QLabel *skeletonNote = new QLabel(
                QStringLiteral("В этой сборке доступны вход, список чатов и трей. "
                               "Отправка сообщений, файлы, «Избранное» и задания "
                               "не входят в текущий объём клиента; новые "
                               "современные функции сюда не переносятся."),
                placeholder);
    skeletonNote->setObjectName(QStringLiteral("skeletonNote"));
    skeletonNote->setWordWrap(true);

    placeholderLayout->addWidget(m_chatHeading);
    placeholderLayout->addWidget(m_chatDetails);
    placeholderLayout->addStretch(1);
    placeholderLayout->addWidget(skeletonNote);

    splitter->addWidget(sidebar);
    splitter->addWidget(placeholder);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes(QList<int>() << 300 << 700);

    pageLayout->addWidget(splitter, 1);
    return page;
}

void MainWindow::createMenus()
{
    QMenu *fileMenu = menuBar()->addMenu(QStringLiteral("Файл"));

    m_logoutAction = fileMenu->addAction(
                QStringLiteral("Выйти из учётной записи"));
    m_logoutAction->setEnabled(false);
    connect(m_logoutAction, &QAction::triggered,
            this, &MainWindow::logoutCurrentUser);

    m_hideToTrayAction = fileMenu->addAction(QStringLiteral("Свернуть в трей"));
    m_hideToTrayAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+W")));
    m_hideToTrayAction->setEnabled(m_tray->isAvailable());
    if (!m_tray->isAvailable())
        m_hideToTrayAction->setStatusTip(
                    QStringLiteral("Область уведомлений недоступна."));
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
    QAction *quitAction = fileMenu->addAction(QStringLiteral("Выход"));
    quitAction->setShortcut(QKeySequence::Quit);
    connect(quitAction, &QAction::triggered, this, &MainWindow::quitApplication);

    QMenu *helpMenu = menuBar()->addMenu(QStringLiteral("Справка"));
    QAction *aboutAction = helpMenu->addAction(QStringLiteral("О программе"));
    connect(aboutAction, &QAction::triggered, this, &MainWindow::showAbout);
}

void MainWindow::updateUserUi()
{
    const QJsonObject user = m_api->currentUser();
    QString displayName = user.value(QStringLiteral("full_name")).toString().trimmed();
    const QString username = user.value(QStringLiteral("username")).toString().trimmed();
    if (displayName.isEmpty())
        displayName = username;
    if (displayName.isEmpty())
        displayName = QStringLiteral("Пользователь");

    QString userToolTip = displayName;
    if (!username.isEmpty() && username != displayName)
        userToolTip += QStringLiteral("\nЛогин: %1").arg(username);
    const QString role = user.value(QStringLiteral("role")).toString();
    if (!role.isEmpty())
        userToolTip += QStringLiteral("\nРоль: %1").arg(role);
    m_userLabel->setText(displayName);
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

void MainWindow::updateUnreadBadge()
{
    int unread = 0;
    for (const QJsonValue &value : m_chats)
        unread += chatUnread(value.toObject());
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

QString MainWindow::chatTitle(const QJsonObject &chat) const
{
    QString title = chat.value(QStringLiteral("title")).toString().trimmed();
    if (title.isEmpty())
        title = chat.value(QStringLiteral("name")).toString().trimmed();
    if (!title.isEmpty())
        return title;

    const QString type = chat.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("saved"))
        return QStringLiteral("Избранное");
    if (type == QLatin1String("group"))
        return QStringLiteral("Групповой чат");
    if (type == QLatin1String("direct")) {
        const QString selfId = m_api->currentUser().value(QStringLiteral("id")).toString();
        const QJsonArray members = chat.value(QStringLiteral("members")).toArray();
        for (const QJsonValue &memberValue : members) {
            const QJsonObject member = memberValue.toObject();
            if (member.value(QStringLiteral("user_id")).toString() == selfId)
                continue;
            const QJsonObject user = member.value(QStringLiteral("user")).toObject();
            QString name = user.value(QStringLiteral("full_name")).toString().trimmed();
            if (name.isEmpty())
                name = user.value(QStringLiteral("username")).toString().trimmed();
            if (!name.isEmpty())
                return name;
        }
        return QStringLiteral("Личный чат");
    }
    return QStringLiteral("Чат");
}

QString MainWindow::chatSubtitle(const QJsonObject &chat)
{
    QStringList parts;
    const QString type = chat.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("saved"))
        parts << QStringLiteral("Избранное: пересылка файлов, не архив");
    else if (type == QLatin1String("direct"))
        parts << QStringLiteral("Личный чат");
    else if (type == QLatin1String("group"))
        parts << QStringLiteral("Групповой чат");
    else
        parts << QStringLiteral("Чат");

    const QJsonObject lastMessage = chat.value(QStringLiteral("last_message")).toObject();
    QString lastText = lastMessage.value(QStringLiteral("text")).toString().simplified();
    if (lastText.isEmpty() && !lastMessage.value(QStringLiteral("attachment")).toObject().isEmpty())
        lastText = QStringLiteral("[файл]");
    if (!lastText.isEmpty()) {
        if (lastText.size() > 120)
            lastText = lastText.left(117) + QStringLiteral("...");
        parts << lastText;
    }

    const int unread = chatUnread(chat);
    if (unread > 0)
        parts << QStringLiteral("Непрочитанных: %1").arg(unread);

    return parts.join(QStringLiteral("\n"));
}

int MainWindow::chatUnread(const QJsonObject &chat)
{
    if (chat.contains(QStringLiteral("unread_count")))
        return qMax(0, chat.value(QStringLiteral("unread_count")).toInt());
    return qMax(0, chat.value(QStringLiteral("unread")).toInt());
}
