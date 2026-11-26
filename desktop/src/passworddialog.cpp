#include "passworddialog.h"

#include "apiclient.h"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

ForcePasswordDialog::ForcePasswordDialog(ApiClient *api,
                                         const QString &currentPassword,
                                         bool currentPasswordKnown,
                                         QWidget *parent)
    : QDialog(parent)
    , m_api(api)
    , m_currentPassword(currentPassword)
    , m_currentKnown(currentPasswordKnown)
{
    setWindowTitle(QStringLiteral("Смените временный пароль"));
    setModal(true);
    setMinimumWidth(430);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(10);

    auto *heading = new QLabel(QStringLiteral("Смените временный пароль"), this);
    heading->setStyleSheet(QStringLiteral("font-size: 18px; font-weight: 600;"));
    layout->addWidget(heading);

    auto *intro = new QLabel(
        QStringLiteral("Вы вошли с временным паролем. Пока пароль не изменён, "
                       "сервер блокирует чаты, файлы и задания. Придумайте "
                       "новый пароль не короче 10 символов."),
        this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setVerticalSpacing(8);

    if (!m_currentKnown) {
        m_currentEdit = new QLineEdit(this);
        m_currentEdit->setObjectName(QStringLiteral("forceCurrentPassword"));
        m_currentEdit->setEchoMode(QLineEdit::Password);
        m_currentEdit->setPlaceholderText(QStringLiteral("Текущий пароль"));
        form->addRow(QStringLiteral("Текущий пароль:"), m_currentEdit);
    }

    m_newEdit = new QLineEdit(this);
    m_newEdit->setObjectName(QStringLiteral("forceNewPassword"));
    m_newEdit->setEchoMode(QLineEdit::Password);
    m_newEdit->setPlaceholderText(QStringLiteral("Новый пароль (не менее 10 символов)"));
    form->addRow(QStringLiteral("Новый пароль:"), m_newEdit);

    m_confirmEdit = new QLineEdit(this);
    m_confirmEdit->setObjectName(QStringLiteral("forceConfirmPassword"));
    m_confirmEdit->setEchoMode(QLineEdit::Password);
    m_confirmEdit->setPlaceholderText(QStringLiteral("Повторите новый пароль"));
    form->addRow(QStringLiteral("Подтверждение:"), m_confirmEdit);
    layout->addLayout(form);

    m_hintLabel = new QLabel(
        QStringLiteral("Пароль передаётся только серверу по TLS и не пишется "
                       "в журналы, настройки или локальный кэш."),
        this);
    m_hintLabel->setWordWrap(true);
    m_hintLabel->setStyleSheet(QStringLiteral("color: palette(text); font-size: 11px;"));
    layout->addWidget(m_hintLabel);

    m_errorLabel = new QLabel(this);
    m_errorLabel->setObjectName(QStringLiteral("forcePasswordError"));
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setStyleSheet(QStringLiteral("color: #EF5350;"));
    m_errorLabel->hide();
    layout->addWidget(m_errorLabel);

    auto *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    m_cancelButton = new QPushButton(QStringLiteral("Отмена"), this);
    m_saveButton = new QPushButton(QStringLiteral("Сменить пароль"), this);
    m_saveButton->setObjectName(QStringLiteral("forcePasswordSave"));
    m_saveButton->setDefault(true);
    buttons->addWidget(m_cancelButton);
    buttons->addWidget(m_saveButton);
    layout->addLayout(buttons);

    connect(m_cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_saveButton, &QPushButton::clicked, this, &ForcePasswordDialog::submit);
    connect(m_newEdit, &QLineEdit::returnPressed, this,
            &ForcePasswordDialog::submit);
    connect(m_confirmEdit, &QLineEdit::returnPressed, this,
            &ForcePasswordDialog::submit);
    if (m_currentEdit) {
        connect(m_currentEdit, &QLineEdit::returnPressed, this,
                &ForcePasswordDialog::submit);
        m_currentEdit->setFocus();
    } else {
        m_newEdit->setFocus();
    }

    connect(m_api, &ApiClient::passwordChanged, this, [this]() {
        if (!m_busy) {
            return;
        }
        m_currentPassword.clear();
        accept();
    });
    connect(m_api, &ApiClient::requestFailedDetailed, this,
            [this](const QString &operation, const QString &message,
                   const QString &, int) {
                if (operation != QStringLiteral("changePassword")) {
                    return;
                }
                setBusy(false);
                showError(message);
            });
    connect(m_api, &ApiClient::unauthorized, this,
            [this](const QString &operation) {
                if (operation != QStringLiteral("changePassword")) {
                    return;
                }
                setBusy(false);
                showError(QStringLiteral(
                    "Сессия истекла. Войдите снова с временным паролем."));
            });
}

QString ForcePasswordDialog::newPassword() const
{
    return m_newEdit ? m_newEdit->text() : QString();
}

QString ForcePasswordDialog::confirmation() const
{
    return m_confirmEdit ? m_confirmEdit->text() : QString();
}

QString ForcePasswordDialog::validationError(const QString &newPassword,
                                             const QString &confirmation,
                                             const QString &currentPassword)
{
    if (newPassword.size() < 10) {
        return QStringLiteral("Новый пароль должен содержать не менее 10 символов.");
    }
    if (newPassword != confirmation) {
        return QStringLiteral("Пароли не совпадают.");
    }
    if (!currentPassword.isEmpty() && newPassword == currentPassword) {
        return QStringLiteral("Новый пароль должен отличаться от временного.");
    }
    return QString();
}

void ForcePasswordDialog::submit()
{
    if (m_busy) {
        return;
    }

    const QString current = m_currentKnown
        ? m_currentPassword
        : (m_currentEdit ? m_currentEdit->text() : QString());
    if (current.isEmpty()) {
        showError(QStringLiteral("Введите текущий пароль."));
        if (m_currentEdit) {
            m_currentEdit->setFocus();
        }
        return;
    }

    const QString error =
        validationError(newPassword(), confirmation(), current);
    if (!error.isEmpty()) {
        showError(error);
        return;
    }

    m_errorLabel->hide();
    setBusy(true);
    m_api->changePassword(current, newPassword());
}

void ForcePasswordDialog::setBusy(bool busy)
{
    m_busy = busy;
    m_saveButton->setEnabled(!busy);
    m_cancelButton->setEnabled(!busy);
    m_saveButton->setText(busy ? QStringLiteral("Сохранение…")
                               : QStringLiteral("Сменить пароль"));
    m_newEdit->setEnabled(!busy);
    m_confirmEdit->setEnabled(!busy);
    if (m_currentEdit) {
        m_currentEdit->setEnabled(!busy);
    }
}

void ForcePasswordDialog::showError(const QString &message)
{
    m_errorLabel->setText(message.isEmpty()
                              ? QStringLiteral("Не удалось сменить пароль.")
                              : message);
    m_errorLabel->show();
}

void ForcePasswordDialog::reject()
{
    if (m_busy) {
        return;
    }
    m_currentPassword.clear();
    QDialog::reject();
}
