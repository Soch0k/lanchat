#include "loginwidget.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSizePolicy>
#include <QTimer>
#include <QVBoxLayout>

LoginWidget::LoginWidget(QWidget *parent)
    : QWidget(parent)
    , m_serverEdit(nullptr)
    , m_usernameEdit(nullptr)
    , m_passwordEdit(nullptr)
    , m_rememberCheck(nullptr)
    , m_loginButton(nullptr)
    , m_statusLabel(nullptr)
    , m_busy(false)
{
    setObjectName(QStringLiteral("loginPage"));

    QVBoxLayout *outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(32, 32, 32, 32);
    outerLayout->addStretch(1);

    QFrame *card = new QFrame(this);
    card->setObjectName(QStringLiteral("loginCard"));
    card->setFrameShape(QFrame::NoFrame);
    card->setMinimumWidth(440);
    card->setMaximumWidth(520);
    card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);

    QVBoxLayout *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(28, 26, 28, 24);
    cardLayout->setSpacing(8);

    QLabel *title = new QLabel(QStringLiteral("ЛанЧат"), card);
    title->setObjectName(QStringLiteral("loginTitle"));

    QLabel *subtitle = new QLabel(
                QStringLiteral("Корпоративный мессенджер для Windows 7"), card);
    subtitle->setObjectName(QStringLiteral("loginSubtitle"));
    subtitle->setWordWrap(true);

    cardLayout->addWidget(title);
    cardLayout->addWidget(subtitle);
    cardLayout->addSpacing(14);

    QGridLayout *form = new QGridLayout;
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(8);
    form->setColumnStretch(1, 1);

    QLabel *serverLabel = new QLabel(QStringLiteral("Адрес сервера"), card);
    m_serverEdit = new QLineEdit(card);
    m_serverEdit->setPlaceholderText(QStringLiteral("https://lanchat.company.local:8443"));
    m_serverEdit->setClearButtonEnabled(true);
    m_serverEdit->setToolTip(QStringLiteral("Можно ввести host:port — клиент добавит https:// и /api/v1."));

    QLabel *usernameLabel = new QLabel(QStringLiteral("Имя пользователя"), card);
    m_usernameEdit = new QLineEdit(card);
    m_usernameEdit->setPlaceholderText(QStringLiteral("ivanov"));
    m_usernameEdit->setClearButtonEnabled(true);

    QLabel *passwordLabel = new QLabel(QStringLiteral("Пароль"), card);
    m_passwordEdit = new QLineEdit(card);
    m_passwordEdit->setEchoMode(QLineEdit::Password);
    m_passwordEdit->setPlaceholderText(QStringLiteral("Пароль"));

    serverLabel->setBuddy(m_serverEdit);
    usernameLabel->setBuddy(m_usernameEdit);
    passwordLabel->setBuddy(m_passwordEdit);

    form->addWidget(serverLabel, 0, 0, Qt::AlignLeft | Qt::AlignVCenter);
    form->addWidget(m_serverEdit, 0, 1);
    form->addWidget(usernameLabel, 1, 0, Qt::AlignLeft | Qt::AlignVCenter);
    form->addWidget(m_usernameEdit, 1, 1);
    form->addWidget(passwordLabel, 2, 0, Qt::AlignLeft | Qt::AlignVCenter);
    form->addWidget(m_passwordEdit, 2, 1);
    cardLayout->addLayout(form);

    QLabel *serverHint = new QLabel(
                QStringLiteral("Порт по умолчанию — 8443. Требуется HTTPS."), card);
    serverHint->setObjectName(QStringLiteral("loginHint"));
    serverHint->setWordWrap(true);
    cardLayout->addWidget(serverHint);
    cardLayout->addSpacing(6);

    m_rememberCheck = new QCheckBox(
                QStringLiteral("Запомнить имя пользователя"), card);
    m_rememberCheck->setChecked(true);
    cardLayout->addWidget(m_rememberCheck);
    cardLayout->addSpacing(6);

    m_statusLabel = new QLabel(card);
    m_statusLabel->setObjectName(QStringLiteral("loginStatus"));
    m_statusLabel->setTextFormat(Qt::PlainText);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setMinimumHeight(38);
    m_statusLabel->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_statusLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cardLayout->addWidget(m_statusLabel);

    m_loginButton = new QPushButton(QStringLiteral("Войти"), card);
    m_loginButton->setObjectName(QStringLiteral("loginButton"));
    m_loginButton->setDefault(true);
    m_loginButton->setAutoDefault(true);
    m_loginButton->setMinimumHeight(36);
    cardLayout->addWidget(m_loginButton);

    QLabel *footer = new QLabel(
                QStringLiteral("Windows 7 · базовая версия · %1")
                .arg(QCoreApplication::applicationVersion()), card);
    footer->setObjectName(QStringLiteral("loginFooter"));
    footer->setAlignment(Qt::AlignCenter);
    cardLayout->addSpacing(4);
    cardLayout->addWidget(footer);

    outerLayout->addWidget(card, 0, Qt::AlignHCenter);
    outerLayout->addStretch(1);

    setStyleSheet(QStringLiteral(
        "QFrame#loginCard {"
        "  background-color: #ffffff;"
        "  border: 1px solid #c9d4df;"
        "  border-radius: 8px;"
        "}"
        "QFrame#loginCard QLabel {"
        "  color: #22313f;"
        "}"
        "QLabel#loginTitle {"
        "  font-size: 22pt;"
        "  font-weight: 600;"
        "  color: #1f3b57;"
        "}"
        "QLabel#loginSubtitle {"
        "  color: #53677a;"
        "  font-size: 10pt;"
        "}"
        "QLabel#loginHint, QLabel#loginFooter {"
        "  color: #7b8b9a;"
        "  font-size: 8.5pt;"
        "}"
        "QLabel#loginStatus {"
        "  color: #5b6b7c;"
        "  font-size: 9pt;"
        "}"
        "QLineEdit {"
        "  min-height: 24px;"
        "  padding: 2px 6px;"
        "  border: 1px solid #b9c6d3;"
        "  border-radius: 4px;"
        "  background-color: #ffffff;"
        "  color: #22313f;"
        "}"
        "QLineEdit:focus {"
        "  border-color: #2f6fad;"
        "}"
        "QLineEdit:disabled {"
        "  background-color: #f1f4f7;"
        "  color: #7b8b9a;"
        "}"
        "QCheckBox {"
        "  color: #33475a;"
        "}"
        "QPushButton#loginButton {"
        "  background-color: #2f6fad;"
        "  color: #ffffff;"
        "  border: none;"
        "  border-radius: 4px;"
        "  padding: 8px 16px;"
        "  font-weight: 600;"
        "}"
        "QPushButton#loginButton:hover {"
        "  background-color: #3b7cb9;"
        "}"
        "QPushButton#loginButton:pressed {"
        "  background-color: #285e92;"
        "}"
        "QPushButton#loginButton:disabled {"
        "  background-color: #9fb3c6;"
        "}"));

    setTabOrder(m_serverEdit, m_usernameEdit);
    setTabOrder(m_usernameEdit, m_passwordEdit);
    setTabOrder(m_passwordEdit, m_rememberCheck);
    setTabOrder(m_rememberCheck, m_loginButton);

    connect(m_loginButton, &QPushButton::clicked, this, &LoginWidget::submit);
    connect(m_passwordEdit, &QLineEdit::returnPressed, this, &LoginWidget::submit);
    connect(m_usernameEdit, &QLineEdit::returnPressed, this, [this]() {
        m_passwordEdit->setFocus();
    });
    connect(m_serverEdit, &QLineEdit::returnPressed, this, [this]() {
        m_usernameEdit->setFocus();
    });

    loadSettings();

    QTimer::singleShot(0, this, [this]() {
        if (m_usernameEdit->text().isEmpty())
            m_usernameEdit->setFocus();
        else
            m_passwordEdit->setFocus();
    });
}

void LoginWidget::setBusy(bool busy)
{
    m_busy = busy;
    m_serverEdit->setEnabled(!busy);
    m_usernameEdit->setEnabled(!busy);
    m_passwordEdit->setEnabled(!busy);
    m_rememberCheck->setEnabled(!busy);
    m_loginButton->setEnabled(!busy);
    m_loginButton->setText(busy ? QStringLiteral("Подключение…") : QStringLiteral("Войти"));

    if (busy)
        setStatus(QStringLiteral("Подключение к серверу…"), false);
}

void LoginWidget::showError(const QString &message)
{
    setBusy(false);
    setStatus(message, true);
    if (!m_passwordEdit->text().isEmpty()) {
        m_passwordEdit->selectAll();
        m_passwordEdit->setFocus();
    }
}

void LoginWidget::showInfo(const QString &message)
{
    setBusy(false);
    setStatus(message, false);
}

void LoginWidget::resetForm()
{
    setBusy(false);
    m_passwordEdit->clear();
    setStatus(QString(), false);
}

void LoginWidget::clearPassword()
{
    m_passwordEdit->clear();
}

QString LoginWidget::serverUrl() const
{
    return m_serverEdit->text().trimmed();
}

void LoginWidget::submit()
{
    if (m_busy)
        return;

    const QString server = m_serverEdit->text().trimmed();
    const QString username = m_usernameEdit->text().trimmed();
    const QString password = m_passwordEdit->text();

    if (server.isEmpty()) {
        showError(QStringLiteral("Введите адрес сервера."));
        m_serverEdit->setFocus();
        return;
    }
    if (username.isEmpty()) {
        showError(QStringLiteral("Введите имя пользователя."));
        m_usernameEdit->setFocus();
        return;
    }
    if (password.isEmpty()) {
        showError(QStringLiteral("Введите пароль."));
        m_passwordEdit->setFocus();
        return;
    }

    setStatus(QString(), false);
    saveSettings();
    setBusy(true);
    emit loginRequested(server, username, password);
}

void LoginWidget::loadSettings()
{
    QSettings settings;
    const QString savedServer =
        settings.value(QStringLiteral("connection/server_url")).toString().trimmed();
    // The corporate server is pre-filled on a fresh profile; the user can
    // still change it if the server moves to another LAN address.
    m_serverEdit->setText(savedServer.isEmpty()
                          ? QStringLiteral("https://192.168.10.6:8443")
                          : savedServer);

    const bool remember =
            settings.value(QStringLiteral("connection/remember_username"), true).toBool();
    m_rememberCheck->setChecked(remember);
    if (remember) {
        m_usernameEdit->setText(
                    settings.value(QStringLiteral("connection/username")).toString());
    }
}

void LoginWidget::saveSettings()
{
    QSettings settings;
    settings.setValue(QStringLiteral("connection/server_url"),
                      m_serverEdit->text().trimmed());
    settings.setValue(QStringLiteral("connection/remember_username"),
                      m_rememberCheck->isChecked());

    if (m_rememberCheck->isChecked()) {
        settings.setValue(QStringLiteral("connection/username"),
                          m_usernameEdit->text().trimmed());
    } else {
        settings.remove(QStringLiteral("connection/username"));
    }
    // The password is intentionally never written to QSettings.
}

void LoginWidget::setStatus(const QString &text, bool isError)
{
    m_statusLabel->setText(text);
    m_statusLabel->setStyleSheet(isError
                                 ? QStringLiteral("color: #b00020;")
                                 : QStringLiteral("color: #5b6b7c;"));
}
