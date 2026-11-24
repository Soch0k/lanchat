#pragma once

#include "models.h"

#include <QByteArray>
#include <QDialog>
#include <QString>
#include <QStringList>
#include <QVector>

class QDateEdit;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;
class QWidget;

class ApiClient;

// Форма выдачи задания. Исполнитель read-only и подставляется по контексту
// (автор сообщения / собеседник в 1:1 / выбранный сотрудник). Дата доступна
// только для «К сроку»; «Срочно» очищает и блокирует её. Приоритеты подписаны
// словами и дополнительно окрашены (серый/жёлтый/красный).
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
    QStringList attachmentIds() const;
    int attachmentCount() const;

    // Добавить файлы к заданию (та же кнопка «Прикрепить»). Файлы проходят
    // существующий upload API; к createTask уходят готовые attachment_ids.
    void attachFiles(const QStringList &paths);

    static QString validationError(const QString &title,
                                   const QString &description,
                                   const QString &priority,
                                   const QString &dueDate,
                                   const QString &assigneeId);

protected:
    void reject() override;

private:
    struct TaskUpload
    {
        QString localId;
        QString filePath;
        QString fileName;
        QString mime;
        QString sha256;
        QString uploadId;
        QByteArray hash;
        qint64 size = 0;
        qint64 sentBytes = 0;
        qint64 chunkSize = 0;
        bool hashing = false;
        bool inFlight = false;
        bool ready = false;
        bool failed = false;
        bool canceled = false;
        Attachment attachment;
        QString error;
    };

    void setupUi();
    void updatePriorityUi();
    void submit();
    void setSubmitting(bool busy);
    void showError(const QString &message);
    void pickFiles();
    void updateAttachmentList();
    void updateSubmitState();
    TaskUpload *findUpload(const QString &localId);
    void startUpload(const QString &localId);
    void uploadNextChunk(const QString &localId);
    void cancelUploads();
    int pendingUploads() const;

    ApiClient *m_api = nullptr;
    QString m_chatId;
    QString m_sourceMessageId;
    QString m_assigneeId;
    QString m_assigneeName;
    QString m_requestId;
    bool m_submitting = false;
    bool m_rejecting = false;

    QLineEdit *m_titleEdit = nullptr;
    QPlainTextEdit *m_descriptionEdit = nullptr;
    QLineEdit *m_assigneeEdit = nullptr;
    QRadioButton *m_normalRadio = nullptr;
    QRadioButton *m_deadlineRadio = nullptr;
    QRadioButton *m_urgentRadio = nullptr;
    QDateEdit *m_dueEdit = nullptr;
    QLabel *m_dueHint = nullptr;
    QLabel *m_errorLabel = nullptr;
    QLabel *m_attachmentsHint = nullptr;
    QListWidget *m_attachmentsList = nullptr;
    QPushButton *m_attachButton = nullptr;
    QPushButton *m_removeAttachmentButton = nullptr;
    QPushButton *m_issueButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QVector<TaskUpload> m_uploads;
};
