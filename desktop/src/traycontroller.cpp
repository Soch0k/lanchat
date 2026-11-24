#include "traycontroller.h"

#include <QAction>
#include <QFont>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QSignalBlocker>

namespace {

QPixmap renderIcon(int size, int badgeCount)
{
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const qreal margin = size * 0.10;
    const QRectF bubble(margin, margin, size - margin * 2.0, size * 0.60);

    QPainterPath path;
    path.addRoundedRect(bubble, size * 0.16, size * 0.16);

    QPainterPath tail;
    tail.moveTo(size * 0.30, bubble.bottom() - 1.0);
    tail.lineTo(size * 0.24, size * 0.88);
    tail.lineTo(size * 0.48, bubble.bottom() - 1.0);
    tail.closeSubpath();
    path = path.united(tail);

    painter.fillPath(path, QColor(0x2F, 0x6F, 0xED));

    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    const qreal dotRadius = qMax(1.2, size * 0.070);
    const qreal dotY = bubble.center().y();
    for (int index = -1; index <= 1; ++index) {
        painter.drawEllipse(QPointF(size * 0.5 + index * size * 0.18, dotY),
                            dotRadius, dotRadius);
    }

    if (badgeCount > 0) {
        const qreal badgeDiameter = size * 0.46;
        const QRectF badgeRect(size - badgeDiameter - size * 0.02,
                               size - badgeDiameter - size * 0.02,
                               badgeDiameter, badgeDiameter);
        painter.setPen(QPen(QColor(255, 255, 255), qMax(1.0, size * 0.04)));
        painter.setBrush(QColor(0xD9, 0x30, 0x25));
        painter.drawEllipse(badgeRect);

        if (size >= 24) {
            QFont font = painter.font();
            font.setBold(true);
            font.setPixelSize(qMax(8, static_cast<int>(size * 0.30)));
            painter.setFont(font);
            painter.setPen(Qt::white);
            const QString text = badgeCount > 99 ? QStringLiteral("99+")
                                                 : QString::number(badgeCount);
            painter.drawText(badgeRect, Qt::AlignCenter, text);
        }
    }
    painter.end();

    return pixmap;
}

} // namespace

TrayController::TrayController(QObject *parent)
    : QObject(parent)
    , m_icon(createIcon())
{
    m_tray = new QSystemTrayIcon(m_icon, this);
    m_tray->setToolTip(QStringLiteral("LanChat — Modern client"));

    m_menu = new QMenu();

    m_openAction = m_menu->addAction(QStringLiteral("Открыть"));
    m_menu->addSeparator();

    m_closeToTrayAction = m_menu->addAction(QStringLiteral("Закрывать в трей"));
    m_closeToTrayAction->setCheckable(true);
    m_closeToTrayAction->setChecked(true);

    m_autostartAction = m_menu->addAction(QStringLiteral("Автозапуск при входе"));
    m_autostartAction->setCheckable(true);

    m_menu->addSeparator();
    m_quitAction = m_menu->addAction(QStringLiteral("Выход"));

    m_tray->setContextMenu(m_menu);

    connect(m_openAction, &QAction::triggered, this, [this]() {
        emit showRequested();
    });
    connect(m_quitAction, &QAction::triggered, this, [this]() {
        emit quitRequested();
    });
    connect(m_closeToTrayAction, &QAction::toggled, this, [this](bool checked) {
        emit closeToTrayChanged(checked);
    });
    connect(m_autostartAction, &QAction::toggled, this, [this](bool checked) {
        emit autostartChanged(checked);
    });
    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger
                    || reason == QSystemTrayIcon::DoubleClick) {
                    emit showRequested();
                }
            });
}

TrayController::~TrayController()
{
    m_tray->hide();
    m_tray->setContextMenu(nullptr);
    delete m_menu;
    m_menu = nullptr;
}

bool TrayController::isAvailable() const
{
    return QSystemTrayIcon::isSystemTrayAvailable();
}

QIcon TrayController::icon() const
{
    return m_icon;
}

void TrayController::show()
{
    m_tray->show();
}

void TrayController::setCloseToTray(bool enabled)
{
    const QSignalBlocker blocker(m_closeToTrayAction);
    m_closeToTrayAction->setChecked(enabled);
}

void TrayController::setAutostart(bool enabled)
{
    const QSignalBlocker blocker(m_autostartAction);
    m_autostartAction->setChecked(enabled);
}

void TrayController::setBadgeCount(int count)
{
    m_badgeCount = qMax(0, count);
    m_tray->setToolTip(
        m_badgeCount > 0
            ? QStringLiteral("LanChat — Modern client | активных заданий: %1")
                  .arg(m_badgeCount)
            : QStringLiteral("LanChat — Modern client"));
    m_icon = createIcon(m_badgeCount);
    m_tray->setIcon(m_icon);
}

void TrayController::showMessage(const QString &title, const QString &text,
                                 QSystemTrayIcon::MessageIcon icon, int timeoutMs)
{
    if (!m_tray->isVisible()) {
        return;
    }
    m_tray->showMessage(title, text, icon, timeoutMs);
}

QIcon TrayController::createIcon(int badgeCount)
{
    QIcon icon;
    for (int size : {16, 20, 24, 32, 48, 64, 128}) {
        icon.addPixmap(renderIcon(size, badgeCount));
    }
    return icon;
}
