#pragma once

#include <QDialog>
#include <QString>

class QDateEdit;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;
class QWidget;

class ApiClient;

// Форма выдачи задания. Исполнитель read-only и подставляется по контексту
// (автор сообщения / собеседник в 1:1 / выбранный сотрудник). Дата доступна
// только для «К сроку»; «Срочно» очищает и блокирует её.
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

    ApiClient *m_api = nullptr;
    QString m_chatId;
    QString m_sourceMessageId;
    QString m_assigneeId;
    QString m_assigneeName;
    QString m_requestId;
    bool m_submitting = false;

    QLineEdit *m_titleEdit = nullptr;
    QPlainTextEdit *m_descriptionEdit = nullptr;
    QLineEdit *m_assigneeEdit = nullptr;
    QRadioButton *m_normalRadio = nullptr;
    QRadioButton *m_deadlineRadio = nullptr;
    QRadioButton *m_urgentRadio = nullptr;
    QDateEdit *m_dueEdit = nullptr;
    QLabel *m_dueHint = nullptr;
    QLabel *m_errorLabel = nullptr;
    QPushButton *m_issueButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
};
