#ifndef TRAYCONTROLLER_H
#define TRAYCONTROLLER_H

#include <QIcon>
#include <QObject>

class QAction;
class QMenu;
class QSystemTrayIcon;

// Owns the QSystemTrayIcon, its context menu, the unread badge and the
// per-user autostart entry in HKCU. Windows 7 shows notifications as balloon
// tips; rich toasts are not available.
class TrayController : public QObject
{
    Q_OBJECT

public:
    explicit TrayController(QObject *parent = nullptr);
    ~TrayController() override;

    static QIcon applicationIcon();

    bool isAvailable() const;
    bool supportsMessages() const;
    bool isDoNotDisturb() const;

    void show();
    void hide();
    void setUserName(const QString &fullName);
    void setUnreadCount(int count);

public slots:
    void notify(const QString &title, const QString &message,
                bool critical = false);

signals:
    void openRequested();
    void toggleRequested();
    void quitRequested();
    void doNotDisturbChanged(bool enabled);
    void autoStartFailed(const QString &message);

private:
    void createMenu();
    void refreshIcon();
    void updateToolTip();
    bool autoStartEnabled() const;
    bool setAutoStart(bool enabled, QString *errorMessage);
    static QIcon buildIcon(int unread);

    QSystemTrayIcon *m_tray;
    QMenu *m_menu;
    QAction *m_openAction;
    QAction *m_dndAction;
    QAction *m_autoStartAction;
    QAction *m_quitAction;
    QString m_userName;
    int m_unreadCount;
    bool m_doNotDisturb;
};

#endif // TRAYCONTROLLER_H
