#ifndef TASKUTILS_H
#define TASKUTILS_H

#include <QDate>
#include <QJsonObject>
#include <QString>

// Pure task rules: labels, priority colours, overdue and form validation.
// Shared by the task dialog, task list and chat task cards.
namespace TaskRules {

const int kTitleMaxLength = 200;
const int kDescriptionMaxLength = 10000;

struct Draft
{
    QString title;
    QString description;
    QString priority;
    QString dueDate;
    QString assigneeId;
};

QString priorityLabel(const QString &priority);
// normal — grey, deadline — yellow, urgent — red.
QString priorityColor(const QString &priority);
QString priorityTextColor(const QString &priority);
QString statusLabel(const QString &status);
QString eventTypeLabel(const QString &type);

bool isOverdue(const QString &dueDate, const QString &status,
               const QDate &today = QDate::currentDate());
bool isTaskOverdue(const QJsonObject &task,
                   const QDate &today = QDate::currentDate());
QString dueDateLabel(const QString &dueDate,
                     const QDate &today = QDate::currentDate());
QString dueSummary(const QJsonObject &task,
                   const QDate &today = QDate::currentDate());
// Empty string means the draft is valid; otherwise a Russian error message.
QString validateDraft(const Draft &draft,
                      const QDate &today = QDate::currentDate());

} // namespace TaskRules

#endif // TASKUTILS_H
