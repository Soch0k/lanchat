#include "loginwidget.h"

#include <QFileDialog>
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

    auto *serverRow = new QWidget(card);
    auto *serverRowLayout = new QHBoxLayout(serverRow);
    serverRowLayout->setContentsMargins(0, 0, 0, 0);
    serverRowLayout->setSpacing(6);

    m_serverEdit = new QLineEdit(serverUrl, serverRow);
    m_serverEdit->setPlaceholderText(QStringLiteral("http://127.0.0.1:8080"));
    m_serverEdit->setClearButtonEnabled(true);

    m_tlsToggle = new QPushButton(QStringLiteral("TLS…"), serverRow);
    m_tlsToggle->setCheckable(true);
    m_tlsToggle->setMaximumWidth(72);
    m_tlsToggle->setToolTip(
        QStringLiteral("Свой CA-сертификат и SHA-256 fingerprint сервера"));
    serverRowLayout->addWidget(m_serverEdit, 1);
    serverRowLayout->addWidget(m_tlsToggle);
    form->addRow(QStringLiteral("Адрес сервера:"), serverRow);

    m_usernameEdit = new QLineEdit(username, card);
    m_usernameEdit->setPlaceholderText(QStringLiteral("Имя пользователя"));
    m_usernameEdit->setClearButtonEnabled(true);
    form->addRow(QStringLiteral("Имя пользователя:"), m_usernameEdit);

    m_passwordEdit = new QLineEdit(card);
    m_passwordEdit->setPlaceholderText(QStringLiteral("Пароль"));
    m_passwordEdit->setEchoMode(QLineEdit::Password);
    form->addRow(QStringLiteral("Пароль:"), m_passwordEdit);

    m_tlsPanel = new QWidget(card);
    auto *tlsLayout = new QFormLayout(m_tlsPanel);
    tlsLayout->setContentsMargins(0, 0, 0, 0);
    tlsLayout->setHorizontalSpacing(8);
    tlsLayout->setVerticalSpacing(8);
    tlsLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    auto *caRow = new QWidget(m_tlsPanel);
    auto *caLayout = new QHBoxLayout(caRow);
    caLayout->setContentsMargins(0, 0, 0, 0);
    caLayout->setSpacing(6);
    m_caFileEdit = new QLineEdit(caRow);
    m_caFileEdit->setPlaceholderText(QStringLiteral("/path/to/ca.pem (PEM или DER)"));
    m_caFileEdit->setClearButtonEnabled(true);
    m_caBrowseButton = new QPushButton(QStringLiteral("Обзор…"), caRow);
    caLayout->addWidget(m_caFileEdit, 1);
    caLayout->addWidget(m_caBrowseButton);
    tlsLayout->addRow(QStringLiteral("CA-сертификат:"), caRow);

    m_fingerprintEdit = new QLineEdit(m_tlsPanel);
    m_fingerprintEdit->setPlaceholderText(
        QStringLiteral("SHA-256 leaf, hex (необязательно)"));
    m_fingerprintEdit->setClearButtonEnabled(true);
    tlsLayout->addRow(QStringLiteral("Fingerprint:"), m_fingerprintEdit);

    auto *tlsHint = new QLabel(
        QStringLiteral("Нужен для самоподписанного сервера. Проверка цепочки и "
                       "имени хоста не отключается; fingerprint — дополнительный "
                       "pin. Укажите https:// в адресе."),
        m_tlsPanel);
    tlsHint->setWordWrap(true);
    tlsHint->setObjectName(QStringLiteral("loginHint"));
    tlsLayout->addRow(tlsHint);

    m_tlsPanel->setVisible(false);

    auto *hint = new QLabel(
        QStringLiteral("Пароль не сохраняется. Refresh-токен хранится в "
                       "защищённом хранилище ОС (Windows — DPAPI, Linux — файл "
                       "с правами 0600) и позволяет восстановить сессию после "
                       "перезапуска."),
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
    cardLayout->addWidget(m_tlsPanel);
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
    connect(m_tlsToggle, &QPushButton::toggled, m_tlsPanel,
            &QWidget::setVisible);
    connect(m_caBrowseButton, &QPushButton::clicked, this,
            &LoginWidget::browseCaFile);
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
    m_tlsToggle->setEnabled(!busy);
    m_tlsPanel->setEnabled(!busy);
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

QString LoginWidget::tlsCaFile() const
{
    // Кнопка «TLS…» — это переключатель использования собственных TLS-
    // настроек, а не только раскрытие панели.
    return m_tlsToggle->isChecked() ? m_caFileEdit->text().trimmed()
                                    : QString();
}

QString LoginWidget::tlsFingerprint() const
{
    return m_tlsToggle->isChecked() ? m_fingerprintEdit->text().trimmed()
                                    : QString();
}

void LoginWidget::setTlsSettings(const QString &caFile, const QString &fingerprint)
{
    m_caFileEdit->setText(caFile);
    m_fingerprintEdit->setText(fingerprint);

    const bool hasCustomTls = !caFile.trimmed().isEmpty()
        || !fingerprint.trimmed().isEmpty();
    m_tlsToggle->setChecked(hasCustomTls);
    m_tlsPanel->setVisible(hasCustomTls);
}

void LoginWidget::browseCaFile()
{
    const QString startPath = m_caFileEdit->text().trimmed();
    const QString fileName = QFileDialog::getOpenFileName(
        this, QStringLiteral("Выбрать CA-сертификат"), startPath,
        QStringLiteral("Сертификаты (*.pem *.crt *.cer *.der);;Все файлы (*)"));
    if (!fileName.isEmpty()) {
        m_caFileEdit->setText(fileName);
    }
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
