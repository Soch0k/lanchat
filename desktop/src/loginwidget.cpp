#include "loginwidget.h"

#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

LoginWidget::LoginWidget(const QString &serverUrl, const QString &username, QWidget *parent)
    : QWidget(parent)
{
    auto *outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(32, 32, 32, 32);
    outerLayout->setSpacing(16);

    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("loginCard"));
    card->setMinimumWidth(420);
    card->setMaximumWidth(520);

    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(28, 28, 28, 28);
    cardLayout->setSpacing(14);

    auto *title = new QLabel(QStringLiteral("LanChat"), card);
    title->setObjectName(QStringLiteral("loginTitle"));

    auto *subtitle = new QLabel(QStringLiteral("Корпоративный мессенджер · Modern client"),
                                card);
    subtitle->setObjectName(QStringLiteral("loginSubtitle"));
    subtitle->setWordWrap(true);

    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(10);

    m_serverEdit = new QLineEdit(serverUrl, card);
    m_serverEdit->setPlaceholderText(QStringLiteral("http://127.0.0.1:8080"));
    m_serverEdit->setClearButtonEnabled(true);
    form->addRow(QStringLiteral("Адрес сервера:"), m_serverEdit);

    m_usernameEdit = new QLineEdit(username, card);
    m_usernameEdit->setPlaceholderText(QStringLiteral("Имя пользователя"));
    m_usernameEdit->setClearButtonEnabled(true);
    form->addRow(QStringLiteral("Имя пользователя:"), m_usernameEdit);

    m_passwordEdit = new QLineEdit(card);
    m_passwordEdit->setPlaceholderText(QStringLiteral("Пароль"));
    m_passwordEdit->setEchoMode(QLineEdit::Password);
    form->addRow(QStringLiteral("Пароль:"), m_passwordEdit);

    auto *hint = new QLabel(
        QStringLiteral("Токен хранится только в памяти этого запуска. "
                       "Пароль не сохраняется."),
        card);
    hint->setWordWrap(true);
    hint->setObjectName(QStringLiteral("loginHint"));

    m_statusLabel = new QLabel(card);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setTextFormat(Qt::PlainText);
    m_statusLabel->setMinimumHeight(38);
    m_statusLabel->setAlignment(Qt::AlignLeft | Qt::AlignTop);

    auto *buttonsLayout = new QHBoxLayout;
    buttonsLayout->setSpacing(10);
    buttonsLayout->addStretch(1);

    m_healthButton = new QPushButton(QStringLiteral("Проверить сервер"), card);
    m_loginButton = new QPushButton(QStringLiteral("Войти"), card);
    m_loginButton->setDefault(true);
    m_loginButton->setMinimumWidth(110);
    buttonsLayout->addWidget(m_healthButton);
    buttonsLayout->addWidget(m_loginButton);

    cardLayout->addWidget(title);
    cardLayout->addWidget(subtitle);
    cardLayout->addSpacing(4);
    cardLayout->addLayout(form);
    cardLayout->addWidget(hint);
    cardLayout->addWidget(m_statusLabel);
    cardLayout->addLayout(buttonsLayout);

    outerLayout->addStretch(1);
    outerLayout->addWidget(card, 0, Qt::AlignHCenter);
    outerLayout->addStretch(1);

    setStyleSheet(QStringLiteral(
        "QFrame#loginCard { border: 1px solid palette(mid); border-radius: 12px; }"
        "QLabel#loginTitle { font-size: 26px; font-weight: 600; }"
        "QLabel#loginSubtitle { color: palette(dark); }"
        "QLabel#loginHint { color: palette(dark); font-size: 11px; }"));

    setTabOrder(m_serverEdit, m_usernameEdit);
    setTabOrder(m_usernameEdit, m_passwordEdit);
    setTabOrder(m_passwordEdit, m_healthButton);
    setTabOrder(m_healthButton, m_loginButton);

    connect(m_loginButton, &QPushButton::clicked, this, &LoginWidget::submitLogin);
    connect(m_healthButton, &QPushButton::clicked, this, &LoginWidget::checkServer);
    connect(m_serverEdit, &QLineEdit::returnPressed, this, &LoginWidget::submitLogin);
    connect(m_usernameEdit, &QLineEdit::returnPressed, this, &LoginWidget::submitLogin);
    connect(m_passwordEdit, &QLineEdit::returnPressed, this, &LoginWidget::submitLogin);
}

void LoginWidget::setBusy(bool busy)
{
    if (m_busy == busy) {
        return;
    }

    m_busy = busy;
    m_serverEdit->setEnabled(!busy);
    m_usernameEdit->setEnabled(!busy);
    m_passwordEdit->setEnabled(!busy);
    m_healthButton->setEnabled(!busy);
    m_loginButton->setEnabled(!busy);
    m_loginButton->setText(busy ? QStringLiteral("Подождите…")
                                : QStringLiteral("Войти"));
}

void LoginWidget::showError(const QString &message)
{
    m_statusLabel->setStyleSheet(QStringLiteral("color: #C62828;"));
    m_statusLabel->setText(QStringLiteral("Ошибка: ") + message);
}

void LoginWidget::showInfo(const QString &message)
{
    m_statusLabel->setStyleSheet(QString());
    m_statusLabel->setText(message);
}

void LoginWidget::clearStatus()
{
    m_statusLabel->setStyleSheet(QString());
    m_statusLabel->clear();
}

void LoginWidget::clearPassword()
{
    m_passwordEdit->clear();
}

void LoginWidget::setServerUrl(const QString &url)
{
    m_serverEdit->setText(url);
}

void LoginWidget::setUsername(const QString &username)
{
    m_usernameEdit->setText(username);
}

void LoginWidget::submitLogin()
{
    if (m_busy) {
        return;
    }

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

    clearStatus();
    emit loginRequested(server, username, password);
}

void LoginWidget::checkServer()
{
    if (m_busy) {
        return;
    }

    const QString server = m_serverEdit->text().trimmed();
    if (server.isEmpty()) {
        showError(QStringLiteral("Введите адрес сервера."));
        m_serverEdit->setFocus();
        return;
    }

    clearStatus();
    showInfo(QStringLiteral("Проверка сервера…"));
    emit healthRequested(server);
}
