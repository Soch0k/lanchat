#include "loginwidget.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSizePolicy>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>

namespace {

// Рисуем шестерню сами: юникод-символ «⚙» есть не во всех шрифтах и как раз
// превращается в квадрат/вопросительный знак на минимальных Linux-темах.
QIcon drawGearIcon(const QColor &color, int size = 24)
{
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(size / 2.0, size / 2.0);

    QPen pen(color, qMax(1.5, size / 12.0));
    pen.setCapStyle(Qt::RoundCap);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);

    const double outer = size * 0.34;
    const double inner = size * 0.20;
    const double tooth = size * 0.10;
    for (int index = 0; index < 8; ++index) {
        const double angle = index * M_PI / 4.0;
        painter.drawLine(QPointF(std::cos(angle) * inner,
                                 std::sin(angle) * inner),
                         QPointF(std::cos(angle) * outer,
                                 std::sin(angle) * outer));
    }
    painter.drawEllipse(QPointF(0, 0), inner, inner);
    painter.drawEllipse(QPointF(0, 0), tooth, tooth);
    painter.end();
    return QIcon(pixmap);
}

} // namespace

LoginWidget::LoginWidget(const QString &serverUrl, const QString &username,
                         QWidget *parent)
    : QWidget(parent)
    , m_serverUrl(serverUrl)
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

    auto *subtitle = new QLabel(
        QStringLiteral("Корпоративный мессенджер. Modern client."), card);
    subtitle->setObjectName(QStringLiteral("loginSubtitle"));
    subtitle->setWordWrap(true);

    // Подписи над полями, а не в отдельной колонке QFormLayout: на Windows
    // при 125/150% масштабировании колонка полей получала разную ширину.
    auto *form = new QVBoxLayout;
    form->setContentsMargins(0, 0, 0, 0);
    form->setSpacing(6);

    auto addField = [card, form](const QString &labelText, QLineEdit *edit) {
        auto *label = new QLabel(labelText, card);
        label->setObjectName(QStringLiteral("loginFieldLabel"));
        label->setBuddy(edit);
        edit->setMinimumHeight(32);
        edit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        form->addWidget(label);
        form->addWidget(edit);
    };

    m_usernameEdit = new QLineEdit(username, card);
    m_usernameEdit->setObjectName(QStringLiteral("loginUsername"));
    m_usernameEdit->setPlaceholderText(QStringLiteral("Имя пользователя"));
    m_usernameEdit->setClearButtonEnabled(true);
    addField(QStringLiteral("Имя пользователя"), m_usernameEdit);
    form->addSpacing(8);

    m_passwordEdit = new QLineEdit(card);
    m_passwordEdit->setObjectName(QStringLiteral("loginPassword"));
    m_passwordEdit->setPlaceholderText(QStringLiteral("Пароль"));
    m_passwordEdit->setEchoMode(QLineEdit::Password);
    addField(QStringLiteral("Пароль"), m_passwordEdit);

    auto *hint = new QLabel(
        QStringLiteral("Пароль не сохраняется. Refresh-токен хранится в "
                       "защищённом хранилище ОС. Сервер, CA и fingerprint "
                       "настраиваются по кнопке с шестернёй."),
        card);
    hint->setWordWrap(true);
    hint->setObjectName(QStringLiteral("loginHint"));

    m_statusLabel = new QLabel(card);
    m_statusLabel->setObjectName(QStringLiteral("loginStatus"));
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setTextFormat(Qt::PlainText);
    m_statusLabel->setMinimumHeight(38);
    m_statusLabel->setAlignment(Qt::AlignLeft | Qt::AlignTop);

    auto *buttonsLayout = new QHBoxLayout;
    buttonsLayout->setSpacing(8);
    buttonsLayout->addStretch(1);

    m_loginButton = new QPushButton(QStringLiteral("Войти"), card);
    m_loginButton->setObjectName(QStringLiteral("loginSubmitButton"));
    m_loginButton->setDefault(true);
    m_loginButton->setMinimumWidth(140);
    m_loginButton->setMinimumHeight(34);
    buttonsLayout->addWidget(m_loginButton);

    m_settingsButton = new QToolButton(card);
    m_settingsButton->setObjectName(QStringLiteral("loginSettingsButton"));
    m_settingsButton->setIcon(drawGearIcon(palette().color(QPalette::ButtonText)));
    m_settingsButton->setIconSize(QSize(20, 20));
    m_settingsButton->setAutoRaise(true);
    m_settingsButton->setToolTip(
        QStringLiteral("Настройки подключения: сервер, CA, fingerprint"));
    m_settingsButton->setAccessibleName(QStringLiteral("Настройки подключения"));
    buttonsLayout->addWidget(m_settingsButton);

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
        "QLabel#loginFieldLabel { font-weight: 600; }"
        "QLabel#loginHint { color: palette(dark); font-size: 11px; }"));

    setTabOrder(m_usernameEdit, m_passwordEdit);
    setTabOrder(m_passwordEdit, m_loginButton);
    setTabOrder(m_loginButton, m_settingsButton);

    connect(m_loginButton, &QPushButton::clicked, this, &LoginWidget::submitLogin);
    connect(m_usernameEdit, &QLineEdit::returnPressed, this,
            &LoginWidget::submitLogin);
    connect(m_passwordEdit, &QLineEdit::returnPressed, this,
            &LoginWidget::submitLogin);
    connect(m_settingsButton, &QToolButton::clicked, this,
            &LoginWidget::settingsRequested);
}

void LoginWidget::setBusy(bool busy)
{
    if (m_busy == busy) {
        return;
    }

    m_busy = busy;
    m_usernameEdit->setEnabled(!busy);
    m_passwordEdit->setEnabled(!busy);
    m_loginButton->setEnabled(!busy);
    m_settingsButton->setEnabled(!busy);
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
    m_serverUrl = url;
}

QString LoginWidget::serverUrl() const
{
    return m_serverUrl;
}

void LoginWidget::setUsername(const QString &username)
{
    m_usernameEdit->setText(username);
}

QString LoginWidget::tlsCaFile() const
{
    return m_tlsCaFile;
}

QString LoginWidget::tlsFingerprint() const
{
    return m_tlsFingerprint;
}

void LoginWidget::setTlsSettings(const QString &caFile,
                                 const QString &fingerprint)
{
    m_tlsCaFile = caFile.trimmed();
    m_tlsFingerprint = fingerprint.trimmed();
}

void LoginWidget::submitLogin()
{
    if (m_busy) {
        return;
    }

    const QString username = m_usernameEdit->text().trimmed();
    const QString password = m_passwordEdit->text();

    if (m_serverUrl.trimmed().isEmpty()) {
        showError(QStringLiteral("Адрес сервера не задан. Откройте настройки "
                                 "подключения (шестерня)."));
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
    emit loginRequested(m_serverUrl, username, password);
}
