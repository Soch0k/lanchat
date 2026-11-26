#include "mainwindow.h"

#include "adminpage.h"
#include "apiclient.h"
#include "appconfig.h"
#include "cache.h"
#include "chatpage.h"
#include "loginwidget.h"
#include "passworddialog.h"
#include "rdpsettingsdialog.h"
#include "securestore.h"
#include "taskspage.h"
#include "traycontroller.h"
#include "wsclient.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStatusBar>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#ifdef LANCHAT_HAVE_QRENCODE
#  include <qrencode.h>
#endif

namespace {

QImage renderQrImage(const QString &payload)
{
#ifdef LANCHAT_HAVE_QRENCODE
    const QByteArray data = payload.toUtf8();
    QRcode *code = QRcode_encodeString(data.constData(), 0, QR_ECLEVEL_M,
                                       QR_MODE_8, 1);
    if (!code) {
        return QImage();
    }

    constexpr int borderModules = 4;
    const int moduleCount = code->width + borderModules * 2;
    const int scale = qBound(2, 360 / moduleCount, 6);
    QImage image(moduleCount * scale, moduleCount * scale,
                 QImage::Format_RGB32);
    image.fill(Qt::white);

    QPainter painter(&image);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::black);
    for (int y = 0; y < code->width; ++y) {
        for (int x = 0; x < code->width; ++x) {
            const unsigned char value =
                code->data[y * code->width + x];
            if ((value & 1) != 0) {
                painter.drawRect((x + borderModules) * scale,
                                 (y + borderModules) * scale, scale, scale);
            }
        }
    }
    painter.end();
    QRcode_free(code);
    return image;
#else
    Q_UNUSED(payload)
    return QImage();
#endif
}

QString formatPairingExpiry(const QString &raw)
{
    if (raw.isEmpty()) {
        return QString();
    }
    QDateTime dateTime = QDateTime::fromString(raw, Qt::ISODateWithMs);
    if (!dateTime.isValid()) {
        dateTime = QDateTime::fromString(raw, Qt::ISODate);
    }
    if (!dateTime.isValid()) {
        return raw;
    }
    return dateTime.toLocalTime().toString(QStringLiteral("dd.MM.yyyy HH:mm"));
}

class PairingDialog : public QDialog
{
public:
    PairingDialog(const QJsonObject &pairing, const QString &pinnedFingerprint,
                  QWidget *parent = nullptr)
        : QDialog(parent)
    {
        setWindowTitle(QStringLiteral("Подключить Android"));
        setModal(true);
        resize(560, 640);

        auto *outerLayout = new QVBoxLayout(this);
        outerLayout->setContentsMargins(12, 12, 12, 12);
        outerLayout->setSpacing(8);

        auto *scrollArea = new QScrollArea(this);
        scrollArea->setWidgetResizable(true);
        scrollArea->setFrameShape(QFrame::NoFrame);
        auto *content = new QWidget(scrollArea);
        auto *layout = new QVBoxLayout(content);
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setSpacing(10);

        auto *title = new QLabel(QStringLiteral("<h3>Подключить Android</h3>"), this);
        layout->addWidget(title);

        auto *intro = new QLabel(
            QStringLiteral("Откройте на телефоне LanChat → «Подключить по QR» "
                           "и отсканируйте код. Пароль в QR не передаётся."),
            this);
        intro->setWordWrap(true);
        layout->addWidget(intro);

        const QString payload = pairing.value(QStringLiteral("qr_payload")).toString();
        const QString serverFingerprint =
            pairing.value(QStringLiteral("server_fingerprint")).toString();

        if (payload.isEmpty()) {
            auto *empty = new QLabel(
                QStringLiteral("Сервер не вернул qr_payload. Пейринг невозможен; "
                               "проверьте реализацию /auth/pairing/start на сервере."),
                this);
            empty->setWordWrap(true);
            empty->setStyleSheet(QStringLiteral("color: #EF5350;"));
            layout->addWidget(empty);
        } else {
            const QImage qrImage = renderQrImage(payload);
            if (!qrImage.isNull()) {
                auto *qrLabel = new QLabel(this);
                qrLabel->setAlignment(Qt::AlignCenter);
                qrLabel->setPixmap(QPixmap::fromImage(qrImage));
                layout->addWidget(qrLabel, 0, Qt::AlignHCenter);
            } else {
#ifdef LANCHAT_HAVE_QRENCODE
                auto *noQr = new QLabel(
                    QStringLiteral("Не удалось сгенерировать QR-код. "
                                   "Используйте payload ниже."),
                    this);
#else
                auto *noQr = new QLabel(
                    QStringLiteral("Клиент собран без libqrencode, поэтому QR-код "
                                   "не отображается. Это не заглушка: используйте "
                                   "payload ниже или передайте его в Android вручную."),
                    this);
#endif
                noQr->setWordWrap(true);
                noQr->setStyleSheet(QStringLiteral("color: #6D4C00;"));
                layout->addWidget(noQr);
            }
        }

        auto *fingerprintTitle = new QLabel(
            QStringLiteral("Fingerprint сервера (SHA-256):"), this);
        layout->addWidget(fingerprintTitle);

        auto *fingerprintLabel = new QLabel(
            serverFingerprint.isEmpty()
                ? QStringLiteral("Сервер не сообщил fingerprint. Получите его из "
                                 "/api/v1/server/info или из CA-файла и сверьте "
                                 "с Android вручную.")
                : serverFingerprint,
            this);
        fingerprintLabel->setWordWrap(true);
        fingerprintLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        fingerprintLabel->setStyleSheet(
            QStringLiteral("font-family: monospace;"));
        layout->addWidget(fingerprintLabel);

        if (!pinnedFingerprint.isEmpty() && !serverFingerprint.isEmpty()) {
            auto *pinnedLabel = new QLabel(
                QStringLiteral("В клиенте закреплён SHA-256: %1. Значения могут "
                               "отличаться, если сервер отдаёт fingerprint CA, а "
                               "клиент проверяет листовой сертификат.")
                    .arg(pinnedFingerprint),
                this);
            pinnedLabel->setWordWrap(true);
            pinnedLabel->setStyleSheet(QStringLiteral("color: palette(text);"));
            layout->addWidget(pinnedLabel);
        }

        const QString expiresAt =
            formatPairingExpiry(pairing.value(QStringLiteral("expires_at")).toString());
        if (!expiresAt.isEmpty()) {
            auto *expiry = new QLabel(
                QStringLiteral("Токен действует до %1; после привязки он "
                               "становится недействительным.")
                    .arg(expiresAt),
                this);
            expiry->setWordWrap(true);
            layout->addWidget(expiry);
        }

        auto *payloadTitle = new QLabel(QStringLiteral("Payload QR:"), this);
        layout->addWidget(payloadTitle);
        auto *payloadEdit = new QPlainTextEdit(payload, this);
        payloadEdit->setReadOnly(true);
        payloadEdit->setMaximumHeight(90);
        payloadEdit->setLineWrapMode(QPlainTextEdit::WidgetWidth);
        layout->addWidget(payloadEdit);

        auto *status = new QLabel(this);
        status->setWordWrap(true);
        layout->addWidget(status);

        auto *copyRow = new QHBoxLayout;
        auto *copyPayload = new QPushButton(
            QStringLiteral("Копировать payload"), this);
        auto *copyFingerprint = new QPushButton(
            QStringLiteral("Копировать fingerprint"), this);
        copyFingerprint->setEnabled(!serverFingerprint.isEmpty());
        copyRow->addWidget(copyPayload);
        copyRow->addWidget(copyFingerprint);
        copyRow->addStretch(1);
        layout->addLayout(copyRow);

        connect(copyPayload, &QPushButton::clicked, this, [payload, status]() {
            QApplication::clipboard()->setText(payload);
            status->setText(QStringLiteral("Payload скопирован в буфер обмена."));
        });
        connect(copyFingerprint, &QPushButton::clicked, this,
                [serverFingerprint, status]() {
                    QApplication::clipboard()->setText(serverFingerprint);
                    status->setText(
                        QStringLiteral("Fingerprint скопирован в буфер обмена."));
                });

        scrollArea->setWidget(content);
        outerLayout->addWidget(scrollArea, 1);

        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        outerLayout->addWidget(buttons);
    }
};

// Скрытые с основного экрана входа параметры подключения: сервер, CA,
// fingerprint и проверка доступности. Настройки сохраняет MainWindow, чтобы
// не дублировать AppConfig внутри виджета.
class ConnectionSettingsDialog : public QDialog
{
public:
    ConnectionSettingsDialog(ApiClient *api, const QString &serverUrl,
                             const QString &caFile,
                             const QString &fingerprint,
                             QWidget *parent = nullptr)
        : QDialog(parent)
        , m_api(api)
    {
        setWindowTitle(QStringLiteral("Настройки подключения"));
        setModal(true);
        setMinimumWidth(520);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 16, 18, 14);
        layout->setSpacing(10);

        auto *heading = new QLabel(
            QStringLiteral("Сервер и проверка TLS"), this);
        heading->setStyleSheet(QStringLiteral("font-size: 17px; font-weight: 600;"));
        layout->addWidget(heading);

        auto *hint = new QLabel(
            QStringLiteral("Эти параметры нужны только для закрытого контура. "
                           "Проверка цепочки сертификатов не отключается; "
                           "fingerprint — дополнительный pin."),
            this);
        hint->setWordWrap(true);
        hint->setStyleSheet(QStringLiteral("color: palette(text);"));
        layout->addWidget(hint);

        auto *form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setVerticalSpacing(8);

        m_serverEdit = new QLineEdit(serverUrl, this);
        m_serverEdit->setObjectName(QStringLiteral("connectionServerUrl"));
        m_serverEdit->setPlaceholderText(
            QStringLiteral("https://192.168.10.6:8443"));
        form->addRow(QStringLiteral("Адрес сервера:"), m_serverEdit);

        auto *caRow = new QWidget(this);
        auto *caLayout = new QHBoxLayout(caRow);
        caLayout->setContentsMargins(0, 0, 0, 0);
        caLayout->setSpacing(6);
        m_caEdit = new QLineEdit(caFile, caRow);
        m_caEdit->setObjectName(QStringLiteral("connectionCaFile"));
        m_caEdit->setPlaceholderText(
            QStringLiteral("Встроенный CA или /path/to/ca.crt"));
        auto *browse = new QPushButton(QStringLiteral("Обзор…"), caRow);
        caLayout->addWidget(m_caEdit, 1);
        caLayout->addWidget(browse);
        form->addRow(QStringLiteral("CA-сертификат:"), caRow);

        m_fingerprintEdit = new QLineEdit(fingerprint, this);
        m_fingerprintEdit->setObjectName(QStringLiteral("connectionFingerprint"));
        m_fingerprintEdit->setPlaceholderText(
            QStringLiteral("SHA-256 leaf, hex (необязательно)"));
        form->addRow(QStringLiteral("Fingerprint:"), m_fingerprintEdit);
        layout->addLayout(form);

        auto *checkRow = new QHBoxLayout;
        m_checkButton = new QPushButton(
            QStringLiteral("Проверить соединение"), this);
        m_checkButton->setObjectName(QStringLiteral("connectionCheckButton"));
        checkRow->addWidget(m_checkButton);
        m_checkStatus = new QLabel(this);
        m_checkStatus->setWordWrap(true);
        checkRow->addWidget(m_checkStatus, 1);
        layout->addLayout(checkRow);

        auto *buttons = new QDialogButtonBox(
            QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
        buttons->button(QDialogButtonBox::Save)
            ->setText(QStringLiteral("Сохранить"));
        buttons->button(QDialogButtonBox::Cancel)
            ->setText(QStringLiteral("Отмена"));
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addWidget(buttons);

        connect(browse, &QPushButton::clicked, this, [this]() {
            const QString fileName = QFileDialog::getOpenFileName(
                this, QStringLiteral("Выбрать CA-сертификат"),
                m_caEdit->text().trimmed(),
                QStringLiteral("Сертификаты (*.pem *.crt *.cer *.der);;Все файлы (*)"));
            if (!fileName.isEmpty()) {
                m_caEdit->setText(fileName);
            }
        });

        connect(m_checkButton, &QPushButton::clicked, this, [this]() {
            if (!m_api) {
                return;
            }
            QString error;
            if (!m_api->setServerUrl(m_serverEdit->text().trimmed())) {
                m_checkStatus->setText(
                    QStringLiteral("Некорректный адрес сервера."));
                return;
            }
            if (!m_api->setTlsOptions(m_caEdit->text().trimmed(),
                                      m_fingerprintEdit->text().trimmed(),
                                      &error)) {
                m_checkStatus->setText(QStringLiteral("TLS: ") + error);
                return;
            }
            m_checking = true;
            m_checkStatus->setText(QStringLiteral("Проверка…"));
            m_checkButton->setEnabled(false);
            m_api->checkHealth();
        });
        connect(m_api, &ApiClient::healthSucceeded, this,
                [this](const QJsonObject &info) {
                    if (!m_checking) {
                        return;
                    }
                    m_checking = false;
                    m_checkButton->setEnabled(true);
                    const QJsonObject server =
                        info.value(QStringLiteral("server")).toObject();
                    QString name = info.value(QStringLiteral("name")).toString();
                    if (name.isEmpty()) {
                        name = server.value(QStringLiteral("name")).toString();
                    }
                    m_checkStatus->setText(
                        name.isEmpty()
                            ? QStringLiteral("Сервер доступен.")
                            : QStringLiteral("Сервер доступен: ") + name);
                });
        connect(m_api, &ApiClient::requestFailed, this,
                [this](const QString &operation, const QString &message) {
                    if (!m_checking
                        || operation != QStringLiteral("health")) {
                        return;
                    }
                    m_checking = false;
                    m_checkButton->setEnabled(true);
                    m_checkStatus->setText(
                        QStringLiteral("Ошибка: ") + message);
                });
    }

    QString serverUrl() const
    {
        return m_serverEdit->text().trimmed();
    }
    QString caFile() const
    {
        return m_caEdit->text().trimmed();
    }
    QString fingerprint() const
    {
        return m_fingerprintEdit->text().trimmed();
    }

private:
    ApiClient *m_api = nullptr;
    QLineEdit *m_serverEdit = nullptr;
    QLineEdit *m_caEdit = nullptr;
    QLineEdit *m_fingerprintEdit = nullptr;
    QPushButton *m_checkButton = nullptr;
    QLabel *m_checkStatus = nullptr;
    bool m_checking = false;
};

} // namespace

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
    connect(m_login, &LoginWidget::settingsRequested, this,
            &MainWindow::showConnectionSettings);
    connect(m_api, &ApiClient::loginSucceeded, this,
            &MainWindow::onLoginSucceeded);
    connect(m_api, &ApiClient::healthSucceeded, this,
            &MainWindow::onHealthSucceeded);
    connect(m_api, &ApiClient::meReceived, this, &MainWindow::onMeReceived);
    connect(m_api, &ApiClient::requestFailed, this,
            &MainWindow::onRequestFailed);
    connect(m_api, &ApiClient::sessionRefreshed, this,
            &MainWindow::onSessionRefreshed);
    connect(m_api, &ApiClient::refreshFailed, this,
            &MainWindow::onRefreshFailed);
    connect(m_api, &ApiClient::pairingStarted, this,
            &MainWindow::onPairingStarted);
    connect(m_api, &ApiClient::tlsFingerprintRotated, this,
            [this](const QString &fingerprint) {
                m_config->setTlsFingerprint(fingerprint);
                m_login->setTlsSettings(m_config->tlsCaFile(), fingerprint);
                m_ws->setTlsConfiguration(m_api->sslConfiguration(),
                                          fingerprint.toLatin1());
                statusBar()->showMessage(
                    QStringLiteral("Сертификат сервера обновлён; "
                                   "новый fingerprint сохранён."),
                    8000);
            });
    connect(m_api, &ApiClient::passwordChangeRequired, this,
            &MainWindow::onPasswordChangeRequired);
    connect(m_api, &ApiClient::clientUpdateChecked, this,
            &MainWindow::onClientUpdateChecked);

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
    connect(m_chatPage, &ChatPage::taskOpenRequested, this,
            &MainWindow::onTaskOpenRequested);
    connect(m_chatPage, &ChatPage::taskNotification, this,
            &MainWindow::onTaskNotification);
    connect(m_chatPage, &ChatPage::taskBadgeChanged, this,
            &MainWindow::onTaskBadgeChanged);
    connect(m_chatPage, &ChatPage::taskChanged, m_tasksPage,
            &TasksPage::applyTaskUpdate);

    connect(m_tasksPage, &TasksPage::backRequested, this,
            &MainWindow::showChatsPage);
    connect(m_tasksPage, &TasksPage::statusMessage, this,
            [this](const QString &message, int timeoutMs) {
                statusBar()->showMessage(message, timeoutMs);
            });
    connect(m_tasksPage, &TasksPage::openChatRequested, this,
            [this](const QString &chatId) {
                showChatsPage();
                m_chatPage->openChatById(chatId);
            });
    connect(m_tasksPage, &TasksPage::activeTaskCountChanged, this,
            &MainWindow::onTaskBadgeChanged);

    connect(m_adminPage, &AdminPage::backRequested, this,
            &MainWindow::showChatsPage);
    connect(m_adminPage, &AdminPage::statusMessage, this,
            [this](const QString &message, int timeoutMs) {
                statusBar()->showMessage(message, timeoutMs);
            });
    connect(m_adminPage, &AdminPage::accessDenied, this, [this]() {
        m_currentRole.clear();
        if (m_adminMenu) {
            m_adminMenu->menuAction()->setVisible(false);
        }
        if (m_adminUsersAction) {
            m_adminUsersAction->setEnabled(false);
            m_adminStorageAction->setEnabled(false);
            m_adminAuditAction->setEnabled(false);
        }
        statusBar()->showMessage(
            QStringLiteral("Сервер отклонил доступ к администрированию: "
                           "нужна роль admin."),
            10000);
        showChatsPage();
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

    const QString caFile = m_config->ensureBundledCa();
    m_login->setTlsSettings(caFile, m_config->tlsFingerprint());
    QString tlsError;
    if (!applyTlsSettings(caFile, m_config->tlsFingerprint(), &tlsError)) {
        qWarning() << "TLS-настройки не применены:" << tlsError;
        m_login->showError(QStringLiteral("TLS: ") + tlsError);
    } else {
        tryRestoreSession();
    }
    // Проверка обновлений не ждёт входа и не блокирует окно.
    m_api->checkForUpdate();
}

void MainWindow::setupUi()
{
    auto *central = new QWidget(this);
    auto *centralLayout = new QVBoxLayout(central);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->setSpacing(0);

    m_updateBanner = new QFrame(central);
    m_updateBanner->setObjectName(QStringLiteral("updateBanner"));
    m_updateBanner->setStyleSheet(QStringLiteral(
        "QFrame#updateBanner { background: #FFF4D6; border-bottom: 1px solid #E3C46A; }"
        "QLabel#updateLabel { color: #5A4300; }"));
    auto *updateLayout = new QHBoxLayout(m_updateBanner);
    updateLayout->setContentsMargins(12, 7, 10, 7);
    updateLayout->setSpacing(10);
    m_updateLabel = new QLabel(m_updateBanner);
    m_updateLabel->setObjectName(QStringLiteral("updateLabel"));
    m_updateLabel->setWordWrap(true);
    m_updateLabel->setTextFormat(Qt::PlainText);
    updateLayout->addWidget(m_updateLabel, 1);
    m_updateButton = new QPushButton(
        QStringLiteral("Скачать обновление"), m_updateBanner);
    m_updateButton->setObjectName(QStringLiteral("updateDownloadButton"));
    updateLayout->addWidget(m_updateButton);
    m_updateDismissButton = new QPushButton(QStringLiteral("Скрыть"), m_updateBanner);
    m_updateDismissButton->setObjectName(QStringLiteral("updateDismissButton"));
    m_updateDismissButton->setFlat(true);
    updateLayout->addWidget(m_updateDismissButton);
    m_updateBanner->hide();
    centralLayout->addWidget(m_updateBanner);

    m_stack = new QStackedWidget(central);
    centralLayout->addWidget(m_stack, 1);
    setCentralWidget(central);

    m_login = new LoginWidget(m_config->serverUrl(), m_config->lastUsername(),
                              m_stack);
    m_stack->addWidget(m_login);

    m_chatPage = new ChatPage(m_api, m_cache, m_ws, m_stack);
    m_stack->addWidget(m_chatPage);

    m_tasksPage = new TasksPage(m_api, m_stack);
    m_stack->addWidget(m_tasksPage);

    m_adminPage = new AdminPage(m_api, m_stack);
    m_stack->addWidget(m_adminPage);
    m_stack->setCurrentWidget(m_login);

    connect(m_updateButton, &QPushButton::clicked, this, [this]() {
        if (m_updateDownloadUrl.isEmpty()) {
            return;
        }
        if (!QDesktopServices::openUrl(QUrl(m_updateDownloadUrl))) {
            statusBar()->showMessage(
                QStringLiteral("Не удалось открыть ссылку на обновление. "
                               "Скачайте установщик через браузер."),
                9000);
        }
    });
    connect(m_updateDismissButton, &QPushButton::clicked, this,
            &MainWindow::hideUpdateBanner);

    // «Чаты» — не выпадающее меню, а прямой переход на страницу чатов.
    // «Новый чат», «Избранное», «Обновить» и поиск живут на самой странице.
    m_chatsPageAction = new QAction(QStringLiteral("Чаты"), this);
    m_chatsPageAction->setObjectName(QStringLiteral("chatsPageAction"));
    m_chatsPageAction->setEnabled(false);
    connect(m_chatsPageAction, &QAction::triggered, this,
            &MainWindow::showChatsPage);
    menuBar()->addAction(m_chatsPageAction);

    auto *tasksMenu = menuBar()->addMenu(QStringLiteral("Задания"));
    m_tasksAction = tasksMenu->addAction(QStringLiteral("Открыть задания"));
    m_tasksAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+T")));
    m_tasksAction->setEnabled(false);
    connect(m_tasksAction, &QAction::triggered, this,
            &MainWindow::showTasksPage);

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

    // Меню создаётся всегда, но видно только роли admin. Пункты открывают
    // соответствующую вкладку AdminPage; сервер независимо проверяет роль.
    m_adminMenu = menuBar()->addMenu(QStringLiteral("Администрирование"));
    m_adminMenu->setObjectName(QStringLiteral("adminMenu"));
    m_adminUsersAction =
        m_adminMenu->addAction(QStringLiteral("Пользователи…"));
    m_adminStorageAction =
        m_adminMenu->addAction(QStringLiteral("Хранилище…"));
    m_adminAuditAction =
        m_adminMenu->addAction(QStringLiteral("Аудит и статус…"));
    m_adminUsersAction->setEnabled(false);
    m_adminStorageAction->setEnabled(false);
    m_adminAuditAction->setEnabled(false);
    m_adminUsersAction->setShortcut(
        QKeySequence(QStringLiteral("Ctrl+Alt+U")));
    m_adminStorageAction->setShortcut(
        QKeySequence(QStringLiteral("Ctrl+Alt+S")));
    m_adminAuditAction->setShortcut(
        QKeySequence(QStringLiteral("Ctrl+Alt+A")));
    connect(m_adminUsersAction, &QAction::triggered, this,
            [this]() { showAdminPage(AdminPage::UsersTab); });
    connect(m_adminStorageAction, &QAction::triggered, this,
            [this]() { showAdminPage(AdminPage::StorageTab); });
    connect(m_adminAuditAction, &QAction::triggered, this,
            [this]() { showAdminPage(AdminPage::AuditTab); });
    m_adminMenu->menuAction()->setVisible(false);

    m_devicesMenu = menuBar()->addMenu(QStringLiteral("Устройства"));
    m_pairAction = m_devicesMenu->addAction(
        QStringLiteral("Подключить Android…"));
    m_pairAction->setEnabled(false);
    m_pairAction->setToolTip(
        QStringLiteral("Создать одноразовый QR-токен для Android (только https)"));
    connect(m_pairAction, &QAction::triggered, this, &MainWindow::startPairing);

    auto *helpMenu = menuBar()->addMenu(QStringLiteral("Справка"));
    auto *aboutAction = helpMenu->addAction(QStringLiteral("О программе"));
    connect(aboutAction, &QAction::triggered, this, &MainWindow::showAbout);

    // Учётная запись — последний пункт меню. До входа называется «Файл»,
    // после входа — логином текущего пользователя.
    m_accountMenu = menuBar()->addMenu(QStringLiteral("Файл"));
    m_accountMenu->setObjectName(QStringLiteral("accountMenu"));
    m_logoutAction = m_accountMenu->addAction(
        QStringLiteral("Сменить пользователя"));
    m_logoutAction->setObjectName(QStringLiteral("switchUserAction"));
    m_logoutAction->setEnabled(false);
    connect(m_logoutAction, &QAction::triggered, this,
            &MainWindow::logoutAccount);

    m_rdpSettingsAction = m_accountMenu->addAction(
        QStringLiteral("Настройки: техподдержка (RDP)…"));
    m_rdpSettingsAction->setObjectName(QStringLiteral("rdpSettingsAction"));
    m_rdpSettingsAction->setEnabled(false);
    m_rdpSettingsAction->setToolTip(
        QStringLiteral("Разрешить администратору RDP-подключение к этому "
                       "компьютеру"));
    connect(m_rdpSettingsAction, &QAction::triggered, this,
            &MainWindow::showRdpSettings);

    m_accountMenu->addSeparator();
    auto *quitAction = m_accountMenu->addAction(QStringLiteral("Выход"));
    quitAction->setShortcut(QKeySequence::Quit);
    connect(quitAction, &QAction::triggered, this,
            &MainWindow::quitApplication);

    m_statusLabel = new QLabel(QStringLiteral("Не в сети"), this);
    m_statusLabel->setToolTip(
        QStringLiteral("Qt 6 Widgets | Windows 10/11 и Linux"));
    statusBar()->addWidget(m_statusLabel);

    m_userLabel = new QLabel(QStringLiteral("Вход не выполнен"), this);
    statusBar()->addPermanentWidget(m_userLabel);

    updatePairingAvailability();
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

    // Закрытие приложения не является выходом из учётной записи: refresh-
    // токен остаётся в SecureStore, чтобы следующий запуск открыл чаты сразу.
    // Для отзыва сессии есть «Выйти из учётной записи».
    m_chatPage->stop();
    m_tasksPage->stop();
    m_quitRequested = true;
    QMainWindow::closeEvent(event);
}

void MainWindow::onLoginRequested(const QString &serverUrl,
                                  const QString &username,
                                  const QString &password)
{
    m_login->clearStatus();
    m_pendingLoginPassword.clear();
    // Ручной вход отменяет ожидание автоматического восстановления.
    m_restoringSession = false;
    m_startupProfilePending = false;
    m_restoredUser = QJsonObject();

    if (!applyTlsFromLogin()) {
        return;
    }

    if (!m_api->setServerUrl(serverUrl)) {
        m_login->setBusy(false);
        m_login->showError(
            QStringLiteral("Некорректный адрес сервера. Пример: "
                           "https://192.168.10.6:8443"));
        return;
    }

    if (!m_api->tlsFingerprint().isEmpty()
        && QUrl(m_api->serverUrl()).scheme() != QStringLiteral("https")) {
        m_login->setBusy(false);
        m_login->showError(
            QStringLiteral("Fingerprint задан, но адрес сервера не https://. "
                           "Используйте https или очистите fingerprint."));
        return;
    }

    m_config->setServerUrl(m_api->serverUrl());
    m_config->setLastUsername(username);
    updatePairingAvailability();

    m_login->setBusy(true);
    m_login->showInfo(QStringLiteral("Подключение к серверу…"));
    // Пароль остаётся в памяти только до ответа login/must_change_password;
    // при успешной смене временного пароля очищается.
    m_pendingLoginPassword = password;
    m_api->login(username, password);
}

void MainWindow::showConnectionSettings()
{
    ConnectionSettingsDialog dialog(m_api, m_config->serverUrl(),
                                    m_login->tlsCaFile(),
                                    m_login->tlsFingerprint(), this);
    const bool accepted = dialog.exec() == QDialog::Accepted;
    if (accepted) {
        QString error;
        if (!m_api->setServerUrl(dialog.serverUrl())) {
            m_login->showError(
                QStringLiteral("Некорректный адрес сервера. Пример: "
                               "https://192.168.10.6:8443"));
            return;
        }
        if (!dialog.fingerprint().isEmpty()
            && QUrl(m_api->serverUrl()).scheme() != QStringLiteral("https")) {
            m_login->showError(
                QStringLiteral("Fingerprint задан, но адрес сервера не "
                               "https://."));
            return;
        }
        if (!applyTlsSettings(dialog.caFile(), dialog.fingerprint(), &error)) {
            m_login->showError(QStringLiteral("TLS: ") + error);
            return;
        }
        m_config->setServerUrl(m_api->serverUrl());
        m_config->setTlsCaFile(dialog.caFile());
        m_config->setTlsFingerprint(dialog.fingerprint());
        m_login->setServerUrl(m_api->serverUrl());
        m_login->setTlsSettings(dialog.caFile(), dialog.fingerprint());
        m_login->showInfo(QStringLiteral("Настройки подключения сохранены."));
        updatePairingAvailability();
        return;
    }

    // Отмена проверки соединения возвращает TLS/URL из сохранённых настроек.
    QString ignored;
    applyTlsSettings(m_config->tlsCaFile(), m_config->tlsFingerprint(),
                     &ignored);
    m_api->setServerUrl(m_config->serverUrl());
}

void MainWindow::onLoginSucceeded(const QJsonObject &user,
                                  const QJsonObject &server,
                                  bool mustChangePassword)
{
    m_restoringSession = false;
    m_startupProfilePending = false;
    m_mustChangePassword = mustChangePassword;
    m_pendingLoginUser = user;
    m_pendingLoginServer = server;

    if (mustChangePassword) {
        m_login->setBusy(false);
        m_login->showInfo(QStringLiteral(
            "Требуется смена временного пароля. Чаты откроются после "
            "установки нового пароля."));
        promptForTemporaryPassword();
        return;
    }

    m_pendingLoginPassword.clear();
    completeLogin(user, server);
}

void MainWindow::promptForTemporaryPassword()
{
    if (m_passwordPromptOpen) {
        return;
    }
    m_passwordPromptOpen = true;

    const bool known = !m_pendingLoginPassword.isEmpty();
    ForcePasswordDialog dialog(m_api, m_pendingLoginPassword, known, this);
    const int result = dialog.exec();
    m_passwordPromptOpen = false;

    if (result != QDialog::Accepted) {
        m_pendingLoginPassword.clear();
        m_api->logout();
        m_mustChangePassword = false;
        m_pendingLoginUser = QJsonObject();
        m_pendingLoginServer = QJsonObject();
        if (m_loggedIn) {
            endSession(QStringLiteral(
                "Пароль не изменён. Войдите снова и смените временный пароль."),
                false);
        } else {
            m_login->setBusy(false);
            m_login->showError(QStringLiteral(
                "Без смены временного пароля сервер не откроет чаты. "
                "Войдите снова и задайте новый пароль."));
        }
        return;
    }

    m_pendingLoginPassword.clear();
    m_mustChangePassword = false;
    if (m_loggedIn) {
        statusBar()->showMessage(QStringLiteral("Пароль изменён."), 5000);
        m_chatPage->refresh();
        m_tasksPage->refresh();
        return;
    }

    const QJsonObject user = m_pendingLoginUser;
    const QJsonObject server = m_pendingLoginServer;
    m_pendingLoginUser = QJsonObject();
    m_pendingLoginServer = QJsonObject();
    completeLogin(user, server);
}

void MainWindow::completeLogin(const QJsonObject &user,
                               const QJsonObject &server)
{
    m_restoredUser = QJsonObject();
    m_pendingLoginUser = QJsonObject();
    m_pendingLoginServer = QJsonObject();
    m_login->setBusy(false);
    m_login->clearPassword();
    m_login->clearStatus();
    m_login->setServerUrl(m_api->serverUrl());

    m_loggedIn = true;
    m_serverName = server.value(QStringLiteral("name")).toString();
    m_currentUser = user;

    const QString username = user.value(QStringLiteral("username")).toString();
    if (!username.isEmpty()) {
        m_config->setLastUsername(username);
        m_login->setUsername(username);
        if (m_accountMenu) {
            m_accountMenu->setTitle(username);
        }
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
    updateAdminAccess(user);
    m_stack->setCurrentWidget(m_chatPage);
    m_logoutAction->setEnabled(true);
    if (m_rdpSettingsAction) {
        m_rdpSettingsAction->setEnabled(true);
    }
    m_statusLabel->setText(QStringLiteral("Подключение…"));
    updatePairingAvailability();
    m_chatPage->start(user);
    m_tasksPage->start(user);
    m_tasksAction->setEnabled(true);
    m_chatsPageAction->setEnabled(true);
    showChatsPage();
    m_api->checkForUpdate();

    if (server.contains(QStringLiteral("protocol"))
        && server.value(QStringLiteral("protocol")).toInt(1) != 2) {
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
        m_currentUser = user;
    }
    if (m_startupProfilePending) {
        m_startupProfilePending = false;
        if (m_loggedIn) {
            const QString username =
                user.value(QStringLiteral("username")).toString();
            if (!username.isEmpty()) {
                m_config->setLastUsername(username);
            }
            updateUserStatus(user);
            updateAdminAccess(user);
            m_chatPage->updateCurrentUser(user);
            m_tasksPage->updateCurrentUser(user);
            return;
        }
    }
    if (m_loggedIn) {
        updateUserStatus(user);
        updateAdminAccess(user);
        m_chatPage->updateCurrentUser(user);
        m_tasksPage->updateCurrentUser(user);
    }
}

void MainWindow::onPasswordChangeRequired()
{
    if (m_passwordPromptOpen || !m_api->hasSession()) {
        return;
    }
    // При логине MainWindow уже открывает диалог по loginSucceeded.
    if (!m_loggedIn && !m_pendingLoginUser.isEmpty()) {
        return;
    }
    promptForTemporaryPassword();
}

void MainWindow::onClientUpdateChecked(const QJsonObject &info)
{
    if (!info.value(QStringLiteral("update_available")).toBool(false)) {
        return;
    }
    showUpdateBanner(info);
}

void MainWindow::showUpdateBanner(const QJsonObject &info)
{
    if (!m_updateBanner || !m_updateLabel || !m_updateButton) {
        return;
    }

    const QString latest =
        info.value(QStringLiteral("latest_version")).toString().trimmed();
    const QString current = QCoreApplication::applicationVersion();
    m_updateVersion = latest;
    if (latest.isEmpty() || latest == current) {
        hideUpdateBanner();
        return;
    }

    QString relative = info.value(QStringLiteral("download_url")).toString();
    if (relative.isEmpty()) {
        relative = QStringLiteral("/api/v1/client/update/file/")
            + QStringLiteral("linux");
    }
    QUrl url(relative);
    if (url.isRelative()) {
        QUrl base(m_api->serverUrl());
        QString basePath = base.path();
        if (!basePath.endsWith(QLatin1Char('/'))) {
            basePath += QLatin1Char('/');
            base.setPath(basePath);
        }
        m_updateDownloadUrl = base.resolved(url).toString();
    } else {
        m_updateDownloadUrl = relative;
    }

    QString text = QStringLiteral("Доступна версия %1 (у вас %2). "
                                  "Скачайте установщик вручную.")
                       .arg(latest, current);
    const QString notes = info.value(QStringLiteral("notes")).toString().trimmed();
    if (!notes.isEmpty()) {
        text += QStringLiteral(" ") + notes;
    }
    if (info.value(QStringLiteral("mandatory")).toBool(false)) {
        text += QStringLiteral(" Это обновление рекомендовано как обязательное.");
    }
    m_updateLabel->setText(text);
    m_updateButton->setText(QStringLiteral("Скачать обновление"));
    m_updateButton->setEnabled(!m_updateDownloadUrl.isEmpty());
    m_updateBanner->show();
}

void MainWindow::hideUpdateBanner()
{
    if (m_updateBanner) {
        m_updateBanner->hide();
    }
}

void MainWindow::onSessionRefreshed()
{
    if (m_restoringSession) {
        m_restoringSession = false;
        // Открываем чаты сразу по данным SecureStore, не дожидаясь /me.
        // Профиль (ФИО/роль) обновится фоновым запросом.
        const QJsonObject user = m_restoredUser;
        m_restoredUser = QJsonObject();
        m_startupProfilePending = true;
        completeLogin(user, QJsonObject());
        m_api->fetchMe();
        return;
    }

    if (m_loggedIn) {
        statusBar()->showMessage(QStringLiteral("Сессия обновлена."), 3000);
    }
}

void MainWindow::onRefreshFailed(const QString &message, bool sessionRejected)
{
    if (m_restoringSession) {
        m_login->setBusy(false);
        if (sessionRejected) {
            m_restoringSession = false;
            m_startupProfilePending = false;
            m_restoredUser = QJsonObject();
            m_login->showError(
                QStringLiteral("Не удалось восстановить сессию: ") + message);
        } else {
            // Refresh-токен не отвергнут: ApiClient повторит refresh, а при
            // успехе onSessionRefreshed откроет чаты.
            m_login->showError(
                QStringLiteral("Не удалось восстановить сессию: ") + message
                + QStringLiteral(" Повтор при восстановлении связи."));
        }
        return;
    }

    if (m_loggedIn) {
        if (!sessionRejected) {
            statusBar()->showMessage(
                QStringLiteral("Не удалось обновить сессию: ") + message, 8000);
        }
        // При sessionRejected ChatPage получит unauthorized и завершит сессию.
        return;
    }

    if (m_startupProfilePending) {
        m_startupProfilePending = false;
        m_login->setBusy(false);
        m_login->showError(
            QStringLiteral("Не удалось загрузить профиль: ") + message);
    }
}

void MainWindow::onPairingStarted(const QJsonObject &pairing)
{
    m_pairingPending = false;
    updatePairingAvailability();

    if (!m_loggedIn) {
        return;
    }

    const QString payload =
        pairing.value(QStringLiteral("qr_payload")).toString();
    if (payload.isEmpty()) {
        QMessageBox::warning(
            this, QStringLiteral("Подключить Android"),
            QStringLiteral("Сервер не вернул qr_payload. Проверьте, что сервер "
                           "поддерживает /auth/pairing/start и TLS."));
        return;
    }

    PairingDialog dialog(pairing, QString::fromLatin1(m_api->tlsFingerprint()),
                         this);
    dialog.exec();
}

bool MainWindow::applyTlsSettings(const QString &caFile,
                                  const QString &fingerprint,
                                  QString *errorMessage)
{
    QString apiError;
    if (!m_api->setTlsOptions(caFile, fingerprint, &apiError)) {
        // ApiClient уже вернулся к системным CA; WS должен использовать ту же
        // конфигурацию, чтобы не остаться со старым CA.
        m_ws->setTlsConfiguration(m_api->sslConfiguration(),
                                  m_api->tlsFingerprint());
        if (errorMessage) {
            *errorMessage = apiError;
        }
        return false;
    }

    m_ws->setTlsConfiguration(m_api->sslConfiguration(),
                              m_api->tlsFingerprint());
    if (errorMessage) {
        errorMessage->clear();
    }
    return true;
}

bool MainWindow::applyTlsFromLogin()
{
    const QString caFile = m_login->tlsCaFile();
    const QString fingerprint = m_login->tlsFingerprint();

    QString error;
    if (!applyTlsSettings(caFile, fingerprint, &error)) {
        m_login->setBusy(false);
        m_login->showError(QStringLiteral("TLS: ") + error);
        return false;
    }

    m_config->setTlsCaFile(caFile);
    m_config->setTlsFingerprint(
        QString::fromLatin1(m_api->tlsFingerprint()));
    return true;
}

void MainWindow::tryRestoreSession()
{
    SecureStore store;
    SecureSession session;
    QString error;
    if (!store.load(&session, &error)) {
        if (!error.isEmpty()) {
            qWarning() << "Не удалось прочитать сохранённую сессию:" << error;
        }
        return;
    }

    if (!session.isValid()) {
        store.clear();
        return;
    }

    const QString serverUrl = m_api->serverUrl();
    if (serverUrl.isEmpty()) {
        return;
    }
    if (session.serverUrl != serverUrl) {
        // Адрес сервера изменился — refresh-токен старого сервера не используем.
        store.clear();
        return;
    }

    const QString lastUsername = m_config->lastUsername();
    if (!lastUsername.isEmpty() && lastUsername != session.username) {
        store.clear();
        return;
    }
    const QString cacheUserId = m_config->cacheUserId();
    if (!cacheUserId.isEmpty() && cacheUserId != session.userId) {
        store.clear();
        return;
    }

    m_restoringSession = true;
    m_restoredUser = QJsonObject();
    m_restoredUser.insert(QStringLiteral("id"), session.userId);
    m_restoredUser.insert(QStringLiteral("username"), session.username);
    m_api->setRestoredSession(session.refreshToken, session.userId,
                              session.username);
    m_login->setBusy(true);
    m_login->showInfo(QStringLiteral("Восстановление сессии…"));
    m_api->refreshSession();
}

void MainWindow::updatePairingAvailability()
{
    const bool tls = QUrl(m_api->serverUrl()).scheme()
        == QStringLiteral("https");
    if (m_devicesMenu) {
        m_devicesMenu->menuAction()->setVisible(tls);
    }
    if (!m_pairAction) {
        return;
    }
    m_pairAction->setEnabled(tls && m_loggedIn && !m_pairingPending);
    m_pairAction->setToolTip(
        tls ? QStringLiteral("Создать одноразовый QR-токен для Android")
            : QStringLiteral("Доступно только при подключении по https://"));
}

void MainWindow::startPairing()
{
    if (!m_loggedIn) {
        statusBar()->showMessage(
            QStringLiteral("Сначала войдите в учётную запись."), 5000);
        return;
    }
    if (QUrl(m_api->serverUrl()).scheme() != QStringLiteral("https")) {
        statusBar()->showMessage(
            QStringLiteral("Подключение Android доступно только по https://."),
            8000);
        return;
    }
    if (m_pairingPending) {
        return;
    }

    m_pairingPending = true;
    updatePairingAvailability();
    statusBar()->showMessage(
        QStringLiteral("Создание pairing-токена…"), 5000);
    m_api->startPairing();
}

void MainWindow::onRequestFailed(const QString &operation,
                                 const QString &message)
{
    if (operation == QStringLiteral("changePassword")) {
        // Ошибку показывает модальный диалог смены пароля.
        return;
    }
    if (operation == QStringLiteral("checkForUpdate")) {
        // Нет манифеста/обновлений — штатная ситуация, не мешаем работе.
        return;
    }
    if (operation == QStringLiteral("me") && m_startupProfilePending) {
        m_startupProfilePending = false;
        m_restoringSession = false;
        if (m_loggedIn) {
            statusBar()->showMessage(
                QStringLiteral("Не удалось обновить профиль: ") + message, 8000);
        } else {
            m_login->setBusy(false);
            m_login->showError(
                QStringLiteral("Не удалось загрузить профиль: ") + message);
        }
        return;
    }

    if (operation == QStringLiteral("startPairing")) {
        m_pairingPending = false;
        updatePairingAvailability();
        if (m_loggedIn) {
            QMessageBox::warning(
                this, QStringLiteral("Подключить Android"),
                QStringLiteral("Не удалось создать pairing-токен: %1\n\n"
                               "Если сервер ещё не реализует "
                               "/auth/pairing/start, обновите сервер.")
                    .arg(message));
        }
        return;
    }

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
        m_pendingLoginPassword.clear();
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

    // Диалог RDP показывает ошибку сам; хост/порт не пишем в журнал.
    if (operation == QStringLiteral("updateRdpProfile")) {
        return;
    }

    // Ошибки чатов/сообщений показывает ChatPage, чтобы не дублировать текст.
    qWarning() << "Ошибка запроса" << operation << ":" << message;
}

void MainWindow::showChatsPage()
{
    if (!m_loggedIn) {
        return;
    }
    m_stack->setCurrentWidget(m_chatPage);
}

void MainWindow::showTasksPage()
{
    if (!m_loggedIn) {
        statusBar()->showMessage(
            QStringLiteral("Сначала войдите в учётную запись."), 5000);
        return;
    }
    m_stack->setCurrentWidget(m_tasksPage);
    m_tasksPage->refresh();
}

void MainWindow::showAdminPage(int tab)
{
    if (!m_loggedIn) {
        statusBar()->showMessage(
            QStringLiteral("Сначала войдите в учётную запись."), 5000);
        return;
    }
    if (m_currentRole != QStringLiteral("admin")
        || !m_adminPage->isAdmin()) {
        statusBar()->showMessage(
            QStringLiteral("Раздел доступен только администратору."), 6000);
        return;
    }
    m_stack->setCurrentWidget(m_adminPage);
    m_adminPage->openTab(tab);
}

void MainWindow::showRdpSettings()
{
    if (!m_loggedIn) {
        statusBar()->showMessage(
            QStringLiteral("Сначала войдите в учётную запись."), 5000);
        return;
    }

    RdpSettingsDialog dialog(m_api, m_currentUser, this);
    connect(&dialog, &RdpSettingsDialog::profileUpdated, this,
            [this](const QJsonObject &user) {
                m_currentUser = user;
                updateUserStatus(user);
            });
    if (dialog.exec() == QDialog::Accepted) {
        statusBar()->showMessage(
            QStringLiteral("RDP-настройки сохранены."), 8000);
    }
}

void MainWindow::updateAdminAccess(const QJsonObject &user)
{
    m_currentRole = user.value(QStringLiteral("role")).toString();
    const bool admin = m_loggedIn
        && m_currentRole == QStringLiteral("admin");
    if (m_adminMenu) {
        m_adminMenu->menuAction()->setVisible(admin);
    }
    if (m_adminUsersAction) {
        m_adminUsersAction->setEnabled(admin);
        m_adminStorageAction->setEnabled(admin);
        m_adminAuditAction->setEnabled(admin);
    }
    if (admin) {
        m_adminPage->start(user);
    } else if (m_adminPage) {
        const bool wasOnAdminPage =
            m_stack && m_stack->currentWidget() == m_adminPage;
        m_adminPage->stop();
        if (wasOnAdminPage && m_loggedIn) {
            showChatsPage();
            statusBar()->showMessage(
                QStringLiteral("Раздел администрирования закрыт: роль "
                               "изменилась."),
                8000);
        }
    }
}

void MainWindow::onTaskBadgeChanged(int count)
{
    if (m_tasksAction) {
        m_tasksAction->setText(
            count > 0 ? QStringLiteral("Задания (%1)").arg(count)
                      : QStringLiteral("Открыть задания"));
    }
    if (m_tray) {
        m_tray->setBadgeCount(count);
        if (m_loggedIn) {
            setWindowIcon(m_tray->icon());
        }
    }
}

void MainWindow::onTaskNotification(const QString &title, const QString &text,
                                    bool urgent)
{
    if (!m_loggedIn) {
        return;
    }
    m_tray->showMessage(
        title, text,
        urgent ? QSystemTrayIcon::Critical : QSystemTrayIcon::Information,
        urgent ? 10000 : 6000);
}

void MainWindow::onTaskOpenRequested(const Task &task)
{
    if (!m_loggedIn || !task.isValid()) {
        return;
    }
    m_tasksPage->openTask(task);
    showTasksPage();
}

void MainWindow::updateUserStatus(const QJsonObject &user)
{
    const QString displayName = userDisplayName(user);
    m_userLabel->setText(displayName);
    const QString username = user.value(QStringLiteral("username")).toString().trimmed();
    if (m_accountMenu && !username.isEmpty()) {
        m_accountMenu->setTitle(username);
    }

    QString tooltip = displayName + QStringLiteral(" | ") + m_api->serverUrl();
    if (!m_serverName.isEmpty()) {
        tooltip = m_serverName + QStringLiteral(" | ") + tooltip;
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
    m_tasksPage->stop();
    m_adminPage->stop();
    m_loggedIn = false;
    m_serverName.clear();
    m_currentRole.clear();
    if (m_adminMenu) {
        m_adminMenu->menuAction()->setVisible(false);
    }
    if (m_adminUsersAction) {
        m_adminUsersAction->setEnabled(false);
        m_adminStorageAction->setEnabled(false);
        m_adminAuditAction->setEnabled(false);
    }
    m_restoringSession = false;
    m_startupProfilePending = false;
    m_pairingPending = false;
    m_passwordPromptOpen = false;
    m_mustChangePassword = false;
    m_pendingLoginPassword.clear();
    m_pendingLoginUser = QJsonObject();
    m_pendingLoginServer = QJsonObject();
    m_restoredUser = QJsonObject();
    m_currentUser = QJsonObject();

    m_login->setBusy(false);
    m_login->setServerUrl(m_config->serverUrl());
    m_login->setUsername(m_config->lastUsername());
    m_login->setTlsSettings(m_config->tlsCaFile(), m_config->tlsFingerprint());
    m_login->clearPassword();
    m_login->clearStatus();
    if (!reason.isEmpty()) {
        m_login->showInfo(reason);
    } else {
        m_login->showInfo(QStringLiteral("Вы вышли из учётной записи."));
    }

    m_stack->setCurrentWidget(m_login);
    m_logoutAction->setEnabled(false);
    m_tasksAction->setEnabled(false);
    m_tasksAction->setText(QStringLiteral("Открыть задания"));
    m_chatsPageAction->setEnabled(false);
    if (m_rdpSettingsAction) {
        m_rdpSettingsAction->setEnabled(false);
    }
    if (m_accountMenu) {
        m_accountMenu->setTitle(QStringLiteral("Файл"));
    }
    m_userLabel->setText(QStringLiteral("Вход не выполнен"));
    m_userLabel->setToolTip(QString());
    m_statusLabel->setText(QStringLiteral("Не в сети"));
    statusBar()->clearMessage();
    updatePairingAvailability();
}

void MainWindow::quitApplication()
{
    m_quitRequested = true;
    m_chatPage->stop();
    m_tasksPage->stop();
    m_adminPage->stop();
    // Сессия сохраняется: refresh-токен понадобится при следующем запуске.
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
            "истории, refresh-сессии и QR-пейринг Android. Задания с "
            "приоритетами и RDP-поддержка администратора — в этой сборке.</p>")
            .arg(QCoreApplication::applicationVersion(),
                 QString::fromLatin1(qVersion())));
}
