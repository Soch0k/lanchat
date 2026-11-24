#include "traycontroller.h"

#include <QAction>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFont>
#include <QMenu>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QSettings>
#include <QSignalBlocker>
#include <QSystemTrayIcon>

namespace {
const char kAutoStartValueName[] = "LanChatWin7";
const char kAutoStartRegistryPath[] =
        "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run";
} // namespace

TrayController::TrayController(QObject *parent)
    : QObject(parent)
    , m_tray(new QSystemTrayIcon(this))
    , m_menu(nullptr)
    , m_openAction(nullptr)
    , m_dndAction(nullptr)
    , m_autoStartAction(nullptr)
    , m_quitAction(nullptr)
    , m_unreadCount(0)
    , m_doNotDisturb(false)
{
    createMenu();
    refreshIcon();
    updateToolTip();

    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
        // Windows 7 has no left-click menu concept: a single click toggles
        // the main window, the context menu is opened by right click.
        if (reason == QSystemTrayIcon::Trigger)
            emit toggleRequested();
        else if (reason == QSystemTrayIcon::DoubleClick)
            emit openRequested();
    });
}

TrayController::~TrayController()
{
    if (m_tray)
        m_tray->hide();
    if (m_tray)
        m_tray->setContextMenu(nullptr);
    delete m_menu;
    m_menu = nullptr;
}

QIcon TrayController::applicationIcon()
{
    return buildIcon(0);
}

bool TrayController::isAvailable() const
{
    return QSystemTrayIcon::isSystemTrayAvailable();
}

bool TrayController::supportsMessages() const
{
    return QSystemTrayIcon::supportsMessages();
}

bool TrayController::isDoNotDisturb() const
{
    return m_doNotDisturb;
}

void TrayController::show()
{
    if (isAvailable())
        m_tray->show();
}

void TrayController::hide()
{
    m_tray->hide();
}

void TrayController::setUserName(const QString &fullName)
{
    m_userName = fullName.trimmed();
    updateToolTip();
}

void TrayController::setUnreadCount(int count)
{
    m_unreadCount = qMax(0, count);
    refreshIcon();
    updateToolTip();
}

void TrayController::notify(const QString &title, const QString &message,
                            bool critical)
{
    if (m_doNotDisturb)
        return;
    if (!m_tray->isVisible() || !QSystemTrayIcon::supportsMessages())
        return;
    m_tray->showMessage(title, message,
                        critical ? QSystemTrayIcon::Critical
                                 : QSystemTrayIcon::Information,
                        5000);
}

void TrayController::createMenu()
{
    m_menu = new QMenu();

    m_openAction = m_menu->addAction(QStringLiteral("Открыть"));
    connect(m_openAction, &QAction::triggered, this, &TrayController::openRequested);

    m_menu->addSeparator();

    QSettings settings;
    m_doNotDisturb = settings.value(
                QStringLiteral("notifications/do_not_disturb"), false).toBool();

    m_dndAction = m_menu->addAction(QStringLiteral("Не беспокоить"));
    m_dndAction->setCheckable(true);
    m_dndAction->setChecked(m_doNotDisturb);
    connect(m_dndAction, &QAction::triggered, this, [this](bool checked) {
        m_doNotDisturb = checked;
        QSettings localSettings;
        localSettings.setValue(QStringLiteral("notifications/do_not_disturb"), checked);
        updateToolTip();
        emit doNotDisturbChanged(checked);
    });

    m_autoStartAction = m_menu->addAction(QStringLiteral("Автозапуск"));
    m_autoStartAction->setCheckable(true);
#ifdef Q_OS_WIN
    m_autoStartAction->setChecked(autoStartEnabled());
    connect(m_autoStartAction, &QAction::triggered, this, [this](bool checked) {
        QString error;
        if (!setAutoStart(checked, &error)) {
            QSignalBlocker blocker(m_autoStartAction);
            m_autoStartAction->setChecked(!checked);
            emit autoStartFailed(error);
        }
    });
#else
    m_autoStartAction->setEnabled(false);
    m_autoStartAction->setToolTip(QStringLiteral("Доступно только в Windows."));
#endif

    m_menu->addSeparator();

    m_quitAction = m_menu->addAction(QStringLiteral("Выход"));
    connect(m_quitAction, &QAction::triggered, this, &TrayController::quitRequested);

    m_tray->setContextMenu(m_menu);
}

void TrayController::refreshIcon()
{
    m_tray->setIcon(buildIcon(m_unreadCount));
}

void TrayController::updateToolTip()
{
    QString tip = QStringLiteral("ЛанЧат — Windows 7");
    if (m_userName.isEmpty())
        tip += QStringLiteral("\nВход не выполнен");
    else
        tip += QStringLiteral("\n") + m_userName;

    if (m_unreadCount > 0)
        tip += QStringLiteral("\nНепрочитанных: %1").arg(m_unreadCount);
    if (m_doNotDisturb)
        tip += QStringLiteral("\nНе беспокоить");

    m_tray->setToolTip(tip);
}

bool TrayController::autoStartEnabled() const
{
#ifdef Q_OS_WIN
    QSettings run(QString::fromLatin1(kAutoStartRegistryPath), QSettings::NativeFormat);
    return run.contains(QString::fromLatin1(kAutoStartValueName));
#else
    return false;
#endif
}

bool TrayController::setAutoStart(bool enabled, QString *errorMessage)
{
#ifdef Q_OS_WIN
    QSettings run(QString::fromLatin1(kAutoStartRegistryPath), QSettings::NativeFormat);
    if (enabled) {
        const QString executable =
                QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        run.setValue(QString::fromLatin1(kAutoStartValueName),
                     QStringLiteral("\"%1\" --minimized").arg(executable));
    } else {
        run.remove(QString::fromLatin1(kAutoStartValueName));
    }
    run.sync();
    if (run.status() != QSettings::NoError) {
        if (errorMessage)
            *errorMessage = QStringLiteral(
                        "Не удалось изменить автозапуск в HKCU. Проверьте права пользователя.");
        return false;
    }
    return true;
#else
    Q_UNUSED(enabled);
    if (errorMessage)
        *errorMessage = QStringLiteral("Автозапуск доступен только в Windows.");
    return false;
#endif
}

QIcon TrayController::buildIcon(int unread)
{
    QIcon icon;

    const int sizes[] = {16, 20, 24, 32, 48, 64};
    for (int size : sizes) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);

        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        const qreal inset = qMax(1.0, size * 0.07);
        QRectF bubble(inset, inset, size - 2.0 * inset, size - 2.0 * inset);
        if (unread > 0)
            bubble.setHeight(bubble.height() * 0.82);

        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(47, 111, 173));
        painter.drawRoundedRect(bubble, size * 0.22, size * 0.22);

        // Small speech-bubble tail.
        QPolygonF tail;
        const qreal tailX = bubble.left() + bubble.width() * 0.26;
        const qreal tailY = bubble.bottom() - 1.0;
        tail << QPointF(tailX, tailY)
             << QPointF(tailX + size * 0.18, tailY)
             << QPointF(tailX + size * 0.03, tailY + size * 0.12);
        painter.drawPolygon(tail);

        QPen linePen(Qt::white);
        linePen.setWidthF(qMax(1.0, size * 0.07));
        linePen.setCapStyle(Qt::RoundCap);
        painter.setPen(linePen);
        const qreal lineLeft = bubble.left() + bubble.width() * 0.24;
        const qreal lineRight = bubble.right() - bubble.width() * 0.24;
        for (int line = 0; line < 2; ++line) {
            const qreal y = bubble.top() + bubble.height() * (0.40 + line * 0.24);
            painter.drawLine(QPointF(lineLeft, y), QPointF(lineRight, y));
        }

        if (unread > 0) {
            const qreal diameter = qMax(qreal(7.0), size * 0.55);
            const QRectF badge(size - diameter - 0.5, 0.5, diameter, diameter);
            painter.setPen(QPen(Qt::white, qMax(1.0, size * 0.04)));
            painter.setBrush(QColor(196, 55, 55));
            painter.drawEllipse(badge);

            QFont font = painter.font();
            font.setBold(true);
            font.setPixelSize(qMax(6, int(diameter * 0.58)));
            painter.setFont(font);
            painter.setPen(Qt::white);
            const QString text = unread > 99
                    ? QStringLiteral("99+")
                    : QString::number(unread);
            painter.drawText(badge.adjusted(-1, -1, 1, 1), Qt::AlignCenter, text);
        }

        painter.end();
        icon.addPixmap(pixmap, QIcon::Normal, QIcon::Off);
    }

    return icon;
}
