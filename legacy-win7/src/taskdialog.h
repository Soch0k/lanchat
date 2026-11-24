#ifndef TASKDIALOG_H
#define TASKDIALOG_H

#include <QDialog>
#include <QJsonObject>
#include <QString>

class QDateEdit;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;

class ApiClient;

// Task form. The assignee is read-only and supplied by the caller from context
// (message author, direct-chat peer, selected employee). "Срочно" clears and
// disables the due date.
class TaskDialog : public QDialog
{
    Q_OBJECT

public:
    TaskDialog(ApiClient *api, const QString &chatId,
               const QString &sourceMessageId, const QString &assigneeId,
               const QString &assigneeName, QWidget *parent = nullptr);

    QString taskTitle() const;
    QString taskDescription() const;
    QString selectedPriority() const;
    QString dueDate() const;
    QString assigneeId() const;

    static QString validationError(const QString &title,
                                   const QString &description,
                                   const QString &priority,
                                   const QString &dueDate,
                                   const QString &assigneeId);

protected:
    void reject() override;

private:
    void setupUi();
    void updatePriorityUi();
    void submit();
    void setSubmitting(bool busy);
    void showError(const QString &message);

    ApiClient *m_api;
    QString m_chatId;
    QString m_sourceMessageId;
    QString m_assigneeId;
    QString m_assigneeName;
    QString m_requestId;
    bool m_submitting;

    QLineEdit *m_titleEdit;
    QPlainTextEdit *m_descriptionEdit;
    QLineEdit *m_assigneeEdit;
    QRadioButton *m_normalRadio;
    QRadioButton *m_deadlineRadio;
    QRadioButton *m_urgentRadio;
    QDateEdit *m_dueEdit;
    QLabel *m_dueHint;
    QLabel *m_errorLabel;
    QPushButton *m_issueButton;
    QPushButton *m_cancelButton;
};

#endif // TASKDIALOG_H
