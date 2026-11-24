#pragma once

#include <QDialog>
#include <QString>

class QLabel;
class QLineEdit;
class QPushButton;

class ApiClient;

// Модальная смена временного пароля сразу после входа.
// currentPasswordKnown=true — пароль только что введён при логине и хранится
// только в памяти диалога; поле не показываем. Иначе (403 на действие)
// просим текущий пароль явно.
class ForcePasswordDialog : public QDialog
{
    Q_OBJECT

public:
    ForcePasswordDialog(ApiClient *api, const QString &currentPassword,
                        bool currentPasswordKnown, QWidget *parent = nullptr);

    QString newPassword() const;
    QString confirmation() const;

    static QString validationError(const QString &newPassword,
                                   const QString &confirmation,
                                   const QString &currentPassword = QString());

protected:
    void reject() override;

private:
    void submit();
    void setBusy(bool busy);
    void showError(const QString &message);

    ApiClient *m_api = nullptr;
    QString m_currentPassword;
    bool m_currentKnown = false;
    bool m_busy = false;

    QLineEdit *m_currentEdit = nullptr;
    QLineEdit *m_newEdit = nullptr;
    QLineEdit *m_confirmEdit = nullptr;
    QLabel *m_errorLabel = nullptr;
    QLabel *m_hintLabel = nullptr;
    QPushButton *m_saveButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
};
