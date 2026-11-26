#include "rdpsettingsdialog.h"

#include "apiclient.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

RdpSettingsDialog::RdpSettingsDialog(ApiClient *api, const QJsonObject &user,
                                     QWidget *parent)
    : QDialog(parent)
    , m_api(api)
    , m_profile(RdpSettings::profileFromUser(user))
{
    setWindowTitle(QStringLiteral("Настройки → Техподдержка (RDP)"));
    setModal(true);
    resize(620, 540);

    setupUi();
    applyProfile(m_profile);

    if (!m_api) {
        m_saveButton->setEnabled(false);
        showError(QStringLiteral("Нет подключения к API: сохранение недоступно."));
        return;
    }

    connect(m_api, &ApiClient::rdpProfileUpdated, this,
            [this](const QJsonObject &updatedUser) {
                m_profile = RdpSettings::profileFromUser(updatedUser);
                m_statusLabel->setText(RdpSettings::statusText(m_profile));
                m_detectResultLabel->clear();
                setBusy(false);
                emit profileUpdated(updatedUser);
                accept();
            });
    connect(m_api, &ApiClient::requestFailedDetailed, this,
            [this](const QString &operation, const QString &message,
                   const QString &code, int httpStatus) {
                if (operation != QStringLiteral("updateRdpProfile")) {
                    return;
                }
                setBusy(false);
                QString text = message;
                if (code == QStringLiteral("AUTH_EXPIRED")
                    || httpStatus == 401) {
                    text = QStringLiteral(
                        "Сессия истекла. Войдите снова и повторите настройку.");
                }
                showError(text);
            });
}

RdpSettings::Profile RdpSettingsDialog::currentProfile() const
{
    return m_profile;
}

void RdpSettingsDialog::setupUi()
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 16, 16, 16);
    outer->setSpacing(10);

    auto *intro = new QLabel(
        QStringLiteral(
            "Разрешите администратору подключиться к этому компьютеру по RDP. "
            "Приложение только передаёт администратору хост и порт; доступ "
            "включается и настраивается в операционной системе."),
        this);
    intro->setWordWrap(true);
    outer->addWidget(intro);

    auto *statusBox = new QGroupBox(QStringLiteral("Текущий статус"), this);
    auto *statusLayout = new QVBoxLayout(statusBox);
    m_statusLabel = new QLabel(statusBox);
    m_statusLabel->setObjectName(QStringLiteral("rdpStatusLabel"));
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    statusLayout->addWidget(m_statusLabel);
    outer->addWidget(statusBox);

    m_enabledCheck = new QCheckBox(
        QStringLiteral("Разрешить администратору RDP-подключение"), this);
    m_enabledCheck->setObjectName(QStringLiteral("rdpEnabledCheck"));
    m_enabledCheck->setChecked(false);
    outer->addWidget(m_enabledCheck);

    auto *formBox = new QGroupBox(QStringLiteral("Параметры подключения"), this);
    auto *form = new QFormLayout(formBox);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    m_hostEdit = new QLineEdit(formBox);
    m_hostEdit->setObjectName(QStringLiteral("rdpHostEdit"));
    m_hostEdit->setPlaceholderText(
        QStringLiteral("Имя компьютера или IP, например 192.168.1.42"));
    m_hostEdit->setClearButtonEnabled(true);
    form->addRow(QStringLiteral("Host (имя/IP)"), m_hostEdit);

    m_portSpin = new QSpinBox(formBox);
    m_portSpin->setObjectName(QStringLiteral("rdpPortSpin"));
    m_portSpin->setRange(1, 65535);
    m_portSpin->setValue(3389);
    form->addRow(QStringLiteral("Порт"), m_portSpin);

    m_hostnameEdit = new QLineEdit(formBox);
    m_hostnameEdit->setObjectName(QStringLiteral("rdpHostnameEdit"));
    m_hostnameEdit->setPlaceholderText(
        QStringLiteral("Имя компьютера, которое увидит администратор"));
    m_hostnameEdit->setClearButtonEnabled(true);
    form->addRow(QStringLiteral("Hostname"), m_hostnameEdit);

    auto *detectRow = new QHBoxLayout;
    m_detectButton = new QPushButton(
        QStringLiteral("Определить мой hostname/IP"), formBox);
    m_detectButton->setObjectName(QStringLiteral("rdpDetectButton"));
    detectRow->addWidget(m_detectButton);
    detectRow->addStretch(1);
    form->addRow(QString(), detectRow);

    m_detectResultLabel = new QLabel(formBox);
    m_detectResultLabel->setObjectName(QStringLiteral("rdpDetectResultLabel"));
    m_detectResultLabel->setWordWrap(true);
    m_detectResultLabel->setStyleSheet(
        QStringLiteral("color: palette(text);"));
    form->addRow(m_detectResultLabel);

    outer->addWidget(formBox);

    auto *warning = new QLabel(
        QStringLiteral(
            "<b>Важно.</b> RDP должен быть включён в операционной системе: "
            "в Windows — «Удалённый рабочий стол», в Linux — xrdp с настроенным "
            "рабочим столом. Порт должен быть доступен только в локальной сети "
            "(LAN); не публикуйте его в интернет. Пароль Windows/Linux не "
            "хранится и не передаётся — администратор вводит его в системном "
            "RDP-клиенте. Приложение не включает RDP за вас."),
        this);
    warning->setObjectName(QStringLiteral("rdpWarningLabel"));
    warning->setWordWrap(true);
    warning->setTextFormat(Qt::RichText);
    warning->setStyleSheet(QStringLiteral(
        "background: #FFF8E1; color: #5D4037; border: 1px solid #FFE082; "
        "border-radius: 4px; padding: 8px;"));
    outer->addWidget(warning);

    m_errorLabel = new QLabel(this);
    m_errorLabel->setObjectName(QStringLiteral("rdpErrorLabel"));
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setStyleSheet(QStringLiteral("color: #EF5350;"));
    m_errorLabel->hide();
    outer->addWidget(m_errorLabel);

    outer->addStretch(1);

    m_buttons = new QDialogButtonBox(
        QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    m_saveButton = m_buttons->button(QDialogButtonBox::Save);
    m_saveButton->setObjectName(QStringLiteral("rdpSaveButton"));
    m_saveButton->setText(QStringLiteral("Сохранить"));
    m_buttons->button(QDialogButtonBox::Cancel)
        ->setObjectName(QStringLiteral("rdpCancelButton"));
    m_buttons->button(QDialogButtonBox::Cancel)->setText(
        QStringLiteral("Отмена"));
    outer->addWidget(m_buttons);

    connect(m_detectButton, &QPushButton::clicked, this,
            &RdpSettingsDialog::detectLocalAddress);
    connect(m_buttons, &QDialogButtonBox::accepted, this,
            &RdpSettingsDialog::save);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void RdpSettingsDialog::applyProfile(const RdpSettings::Profile &profile)
{
    m_profile = profile;
    const QString hostname = RdpSettings::machineHostname();

    m_enabledCheck->setChecked(profile.enabled);
    m_hostEdit->setText(profile.host.isEmpty() ? RdpSettings::defaultHost()
                                               : profile.host);
    m_portSpin->setValue(profile.port >= 1 && profile.port <= 65535
                             ? profile.port
                             : 3389);
    m_hostnameEdit->setText(profile.hostname.isEmpty() ? hostname
                                                       : profile.hostname);
    m_statusLabel->setText(RdpSettings::statusText(profile));
    m_detectResultLabel->clear();
    clearError();
}

RdpSettings::Profile RdpSettingsDialog::collectProfile() const
{
    RdpSettings::Profile profile;
    profile.host = m_hostEdit->text().trimmed();
    profile.port = m_portSpin->value();
    profile.enabled = m_enabledCheck->isChecked();
    profile.hostname = m_hostnameEdit->text().trimmed();
    return profile;
}

void RdpSettingsDialog::detectLocalAddress()
{
    if (m_busy) {
        return;
    }

    const QString hostname = RdpSettings::machineHostname();
    const QString lanAddress = RdpSettings::preferredLanAddress();
    const QString host = RdpSettings::detectedHost();

    m_hostEdit->setText(host);
    if (!hostname.isEmpty()) {
        m_hostnameEdit->setText(hostname);
    }

    QString details = QStringLiteral("Определён host: %1.").arg(host);
    if (!lanAddress.isEmpty()) {
        details += QStringLiteral(" LAN-IP: %1.").arg(lanAddress);
    }
    if (!hostname.isEmpty()) {
        details += QStringLiteral(" Hostname: %1.").arg(hostname);
    }
    details += QStringLiteral(
        " Проверьте значение и при необходимости измените вручную.");
    m_detectResultLabel->setText(details);
    clearError();
}

void RdpSettingsDialog::save()
{
    if (m_busy || !m_api) {
        return;
    }

    const RdpSettings::Profile profile = collectProfile();
    QString error;
    if (!RdpSettings::validateProfile(profile, &error)) {
        showError(error);
        if (profile.enabled && profile.host.trimmed().isEmpty()) {
            m_hostEdit->setFocus();
        } else if (profile.port < 1 || profile.port > 65535) {
            m_portSpin->setFocus();
        } else {
            m_hostnameEdit->setFocus();
        }
        return;
    }

    clearError();
    setBusy(true);
    m_api->updateRdpProfile(profile.host, profile.port, profile.enabled,
                            profile.hostname);
}

void RdpSettingsDialog::setBusy(bool busy)
{
    m_busy = busy;
    m_enabledCheck->setEnabled(!busy);
    m_hostEdit->setEnabled(!busy);
    m_portSpin->setEnabled(!busy);
    m_hostnameEdit->setEnabled(!busy);
    m_detectButton->setEnabled(!busy);
    m_saveButton->setEnabled(!busy);
    if (m_buttons) {
        m_buttons->button(QDialogButtonBox::Cancel)->setEnabled(!busy);
    }
    if (busy) {
        m_saveButton->setText(QStringLiteral("Сохранение…"));
    } else {
        m_saveButton->setText(QStringLiteral("Сохранить"));
    }
}

void RdpSettingsDialog::showError(const QString &message)
{
    m_errorLabel->setText(message);
    m_errorLabel->setVisible(!message.isEmpty());
}

void RdpSettingsDialog::clearError()
{
    m_errorLabel->clear();
    m_errorLabel->hide();
}
