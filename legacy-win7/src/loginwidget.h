#ifndef LOGINWIDGET_H
#define LOGINWIDGET_H

#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;

// Login form. It never persists the password; only the server address and,
// optionally, the user name are written to QSettings.
class LoginWidget : public QWidget
{
    Q_OBJECT

public:
    explicit LoginWidget(QWidget *parent = nullptr);

    void setBusy(bool busy);
    void showError(const QString &message);
    void showInfo(const QString &message);
    void resetForm();
    void clearPassword();
    QString serverUrl() const;

signals:
    void loginRequested(const QString &serverUrl,
                        const QString &username,
                        const QString &password);

private slots:
    void submit();

private:
    void loadSettings();
    void saveSettings();
    void setStatus(const QString &text, bool isError);

    QLineEdit *m_serverEdit;
    QLineEdit *m_usernameEdit;
    QLineEdit *m_passwordEdit;
    QCheckBox *m_rememberCheck;
    QPushButton *m_loginButton;
    QLabel *m_statusLabel;
    bool m_busy;
};

#endif // LOGINWIDGET_H
