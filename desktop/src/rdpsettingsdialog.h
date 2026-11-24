#pragma once

#include "rdpsettings.h"

#include <QDialog>
#include <QJsonObject>

class ApiClient;
class QCheckBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

// «Настройки → Техподдержка (RDP)»: пользовательский opt-in для подключения
// администратора. Диалог не хранит паролей и не включает RDP в ОС.
class RdpSettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit RdpSettingsDialog(ApiClient *api, const QJsonObject &user,
                               QWidget *parent = nullptr);

    RdpSettings::Profile currentProfile() const;

signals:
    void profileUpdated(const QJsonObject &user);

private:
    void setupUi();
    void applyProfile(const RdpSettings::Profile &profile);
    RdpSettings::Profile collectProfile() const;
    void detectLocalAddress();
    void save();
    void setBusy(bool busy);
    void showError(const QString &message);
    void clearError();

    ApiClient *m_api = nullptr;
    RdpSettings::Profile m_profile;

    QCheckBox *m_enabledCheck = nullptr;
    QLineEdit *m_hostEdit = nullptr;
    QSpinBox *m_portSpin = nullptr;
    QLineEdit *m_hostnameEdit = nullptr;
    QPushButton *m_detectButton = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_detectResultLabel = nullptr;
    QLabel *m_errorLabel = nullptr;
    QDialogButtonBox *m_buttons = nullptr;
    QPushButton *m_saveButton = nullptr;
    bool m_busy = false;
};
