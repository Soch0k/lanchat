#pragma once

#include <QIcon>
#include <QObject>
#include <QSystemTrayIcon>

class QAction;
class QMenu;

// Иконка в системном трее. Не хранит настройки сам — сообщает о действиях.
class TrayController : public QObject
{
    Q_OBJECT

public:
    explicit TrayController(QObject *parent = nullptr);
    ~TrayController() override;

    bool isAvailable() const;
    QIcon icon() const;

    void show();
    void setCloseToTray(bool enabled);
    void setAutostart(bool enabled);
    void setBadgeCount(int count);
    void showMessage(const QString &title, const QString &text,
                     QSystemTrayIcon::MessageIcon icon = QSystemTrayIcon::Information,
                     int timeoutMs = 5000);

signals:
    void showRequested();
    void quitRequested();
    void closeToTrayChanged(bool enabled);
    void autostartChanged(bool enabled);

private:
    static QIcon createIcon(int badgeCount = 0);

    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_menu = nullptr;
    QAction *m_openAction = nullptr;
    QAction *m_closeToTrayAction = nullptr;
    QAction *m_autostartAction = nullptr;
    QAction *m_quitAction = nullptr;
    QIcon m_icon;
    int m_badgeCount = 0;
};
