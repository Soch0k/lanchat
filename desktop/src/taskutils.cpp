#include "taskutils.h"

#include <QDateTime>

namespace TaskRules {

QString priorityLabel(const QString &priority)
{
    if (priority == QStringLiteral("deadline")) {
        return QStringLiteral("К сроку");
    }
    if (priority == QStringLiteral("urgent")) {
        return QStringLiteral("Срочно");
    }
    return QStringLiteral("Обычное");
}

QString priorityColor(const QString &priority)
{
    if (priority == QStringLiteral("deadline")) {
        return QStringLiteral("#E0A800");
    }
    if (priority == QStringLiteral("urgent")) {
        return QStringLiteral("#D93025");
    }
    return QStringLiteral("#8A8F98");
}

QString priorityTextColor(const QString &priority)
{
    if (priority == QStringLiteral("deadline")) {
        return QStringLiteral("#5A4300");
    }
    if (priority == QStringLiteral("urgent")) {
        return QStringLiteral("#FFFFFF");
    }
    return QStringLiteral("#FFFFFF");
}

QString statusLabel(const QString &status)
{
    if (status == QStringLiteral("in_progress")) {
        return QStringLiteral("В работе");
    }
    if (status == QStringLiteral("done")) {
        return QStringLiteral("Выполнено");
    }
    if (status == QStringLiteral("cancelled")) {
        return QStringLiteral("Отменено");
    }
    return QStringLiteral("Новое");
}

QString eventTypeLabel(const QString &type)
{
    if (type == QStringLiteral("created")) {
        return QStringLiteral("Создано");
    }
    if (type == QStringLiteral("assigned")) {
        return QStringLiteral("Назначено");
    }
    if (type == QStringLiteral("reassigned")) {
        return QStringLiteral("Переназначено");
    }
    if (type == QStringLiteral("updated")) {
        return QStringLiteral("Изменено");
    }
    if (type == QStringLiteral("status_changed")) {
        return QStringLiteral("Статус изменён");
    }
    if (type == QStringLiteral("cancelled")) {
        return QStringLiteral("Отменено");
    }
    if (type == QStringLiteral("reopened")) {
        return QStringLiteral("Переоткрыто");
    }
    if (type == QStringLiteral("attachment_added")) {
        return QStringLiteral("Добавлено вложение");
    }
    if (type == QStringLiteral("attachment_removed")) {
        return QStringLiteral("Удалено вложение");
    }
    if (type == QStringLiteral("admin_viewed")) {
        return QStringLiteral("Просмотр администратором");
    }
    return type;
}

bool isOverdue(const QString &dueDate, const QString &status,
               const QDate &today)
{
    if (status == QStringLiteral("done")
        || status == QStringLiteral("cancelled")) {
        return false;
    }
    const QDate due = QDate::fromString(dueDate, QStringLiteral("yyyy-MM-dd"));
    return due.isValid() && due < today;
}

bool isTaskOverdue(const Task &task, const QDate &today)
{
    if (task.status == QStringLiteral("done")
        || task.status == QStringLiteral("cancelled")) {
        return false;
    }
    return task.overdue || isOverdue(task.dueDate, task.status, today);
}

QString dueDateLabel(const QString &dueDate, const QDate &today)
{
    const QDate due = QDate::fromString(dueDate, QStringLiteral("yyyy-MM-dd"));
    if (!due.isValid()) {
        return dueDate;
    }
    if (due == today) {
        return QStringLiteral("сегодня");
    }
    if (due == today.addDays(1)) {
        return QStringLiteral("завтра");
    }
    return due.toString(QStringLiteral("dd.MM.yyyy"));
}

QString dueSummary(const Task &task, const QDate &today)
{
    if (task.priority == QStringLiteral("urgent")) {
        return QStringLiteral("Срочно");
    }
    if (task.priority == QStringLiteral("deadline") && !task.dueDate.isEmpty()) {
        return QStringLiteral("К сроку: ") + dueDateLabel(task.dueDate, today);
    }
    return QStringLiteral("Без срока");
}

QString dueDateForPriorityChange(const QString &priority,
                                 const QString &currentDueDate)
{
    if (priority == QStringLiteral("deadline")) {
        return currentDueDate;
    }
    return QString();
}

QString validateDraft(const Draft &draft, const QDate &today)
{
    const QString title = draft.title.trimmed();
    if (title.isEmpty()) {
        return QStringLiteral("Укажите заголовок задания.");
    }
    if (title.size() > kTitleMaxLength) {
        return QStringLiteral("Заголовок слишком длинный (максимум %1 символов).")
            .arg(kTitleMaxLength);
    }
    if (draft.description.size() > kDescriptionMaxLength) {
        return QStringLiteral("Описание слишком длинное (максимум %1 символов).")
            .arg(kDescriptionMaxLength);
    }
    if (draft.assigneeId.trimmed().isEmpty()) {
        return QStringLiteral("Не удалось определить исполнителя. "
                              "Выберите сообщение или сотрудника.");
    }

    const bool knownPriority =
        draft.priority == QStringLiteral("normal")
        || draft.priority == QStringLiteral("deadline")
        || draft.priority == QStringLiteral("urgent");
    if (!knownPriority) {
        return QStringLiteral("Неизвестный приоритет задания.");
    }

    const QString due = draft.dueDate.trimmed();
    if (draft.priority == QStringLiteral("deadline")) {
        if (due.isEmpty()) {
            return QStringLiteral("Выберите дату срока.");
        }
        const QDate dueDate = QDate::fromString(due, QStringLiteral("yyyy-MM-dd"));
        if (!dueDate.isValid()) {
            return QStringLiteral("Дата срока указана неверно.");
        }
        if (dueDate < today) {
            return QStringLiteral("Дата не может быть в прошлом.");
        }
    } else if (!due.isEmpty()) {
        return QStringLiteral("Для приоритета «%1» дата не требуется.")
            .arg(priorityLabel(draft.priority));
    }
    return QString();
}

QString formatTaskDateTime(qint64 timestampMs)
{
    if (timestampMs <= 0) {
        return QStringLiteral("—");
    }
    return QDateTime::fromMSecsSinceEpoch(timestampMs)
        .toString(QStringLiteral("dd.MM.yyyy HH:mm"));
}

} // namespace TaskRules
