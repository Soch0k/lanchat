#pragma once

#include "models.h"

#include <QDate>
#include <QString>

// Чистые правила заданий: подписи, цвета, просрочка и валидация формы.
// Вынесены из UI, чтобы их можно было проверить mock-тестами без окна.
namespace TaskRules {

constexpr int kTitleMaxLength = 200;
constexpr int kDescriptionMaxLength = 10000;

struct Draft
{
    QString title;
    QString description;
    QString priority = QStringLiteral("normal");
    QString dueDate;
    QString assigneeId;
};

QString priorityLabel(const QString &priority);
// Цвет полосы карточки: normal — серый, deadline — жёлтый, urgent — красный.
QString priorityColor(const QString &priority);
QString priorityTextColor(const QString &priority);
QString statusLabel(const QString &status);
QString eventTypeLabel(const QString &type);

// Просрочка — due_date < today и статус не done/cancelled. Приоритет не
// меняется: просроченное «К сроку» остаётся жёлтым, но получает бейдж.
bool isOverdue(const QString &dueDate, const QString &status,
               const QDate &today = QDate::currentDate());
bool isTaskOverdue(const Task &task,
                   const QDate &today = QDate::currentDate());

QString dueDateLabel(const QString &dueDate,
                     const QDate &today = QDate::currentDate());
// «Срочно», «К сроку: 25.11.2026» или «Без срока».
QString dueSummary(const Task &task,
                   const QDate &today = QDate::currentDate());

// Смена приоритета: normal/urgent очищают дату, deadline сохраняет уже
// выбранную (после urgent она пустая и её нужно выбрать заново).
QString dueDateForPriorityChange(const QString &priority,
                                 const QString &currentDueDate);

// Возвращает пустую строку, если черновик корректен, иначе текст ошибки для
// формы. due_date проверяется как ISO YYYY-MM-DD и не может быть в прошлом.
QString validateDraft(const Draft &draft,
                      const QDate &today = QDate::currentDate());

QString formatTaskDateTime(qint64 timestampMs);

} // namespace TaskRules
