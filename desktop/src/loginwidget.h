#pragma once

#include <QString>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;

// Экран входа. Показывает только логин и пароль; адрес сервера, CA и
// fingerprint редактируются в отдельном диалоге по кнопке-шестерне.
// Не ходит в сеть самостоятельно: только отдаёт сигналы.
class LoginWidget : public QWidget
{
    Q_OBJECT

public:
    explicit LoginWidget(const QString &serverUrl, const QString &username,
                         QWidget *parent = nullptr);

    void setBusy(bool busy);
    void showError(const QString &message);
    void showInfo(const QString &message);
    void clearStatus();
    void clearPassword();

    void setServerUrl(const QString &url);
    QString serverUrl() const;
    void setUsername(const QString &username);

    // TLS-настройки текущего входа. Пустые значения — использовать системные
    // CA и не проверять дополнительный fingerprint.
    QString tlsCaFile() const;
    QString tlsFingerprint() const;
    void setTlsSettings(const QString &caFile, const QString &fingerprint);

signals:
    void loginRequested(const QString &serverUrl, const QString &username,
                        const QString &password);
    void settingsRequested();

private:
    void submitLogin();

    QString m_serverUrl;
    QString m_tlsCaFile;
    QString m_tlsFingerprint;

    QLineEdit *m_usernameEdit = nullptr;
    QLineEdit *m_passwordEdit = nullptr;
    QPushButton *m_loginButton = nullptr;
    QToolButton *m_settingsButton = nullptr;
    QLabel *m_statusLabel = nullptr;
    bool m_busy = false;
};
