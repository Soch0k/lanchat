#pragma once

#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;

// Экран входа. Не ходит в сеть самостоятельно: только отдаёт сигналы.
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
    void setUsername(const QString &username);

    // TLS-настройки текущего входа. Пустые значения — использовать системные
    // CA и не проверять дополнительный fingerprint.
    QString tlsCaFile() const;
    QString tlsFingerprint() const;
    void setTlsSettings(const QString &caFile, const QString &fingerprint);

signals:
    void loginRequested(const QString &serverUrl, const QString &username,
                        const QString &password);
    void healthRequested(const QString &serverUrl);

private:
    void submitLogin();
    void checkServer();
    void browseCaFile();

    QLineEdit *m_serverEdit = nullptr;
    QLineEdit *m_usernameEdit = nullptr;
    QLineEdit *m_passwordEdit = nullptr;
    QPushButton *m_loginButton = nullptr;
    QPushButton *m_healthButton = nullptr;
    QPushButton *m_tlsToggle = nullptr;
    QWidget *m_tlsPanel = nullptr;
    QLineEdit *m_caFileEdit = nullptr;
    QLineEdit *m_fingerprintEdit = nullptr;
    QPushButton *m_caBrowseButton = nullptr;
    QLabel *m_statusLabel = nullptr;
    bool m_busy = false;
};
