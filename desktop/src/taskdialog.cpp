#include "taskdialog.h"

#include "apiclient.h"
#include "taskutils.h"

#include <QButtonGroup>
#include <QColor>
#include <QCryptographicHash>
#include <QDate>
#include <QDateEdit>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeDatabase>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace {

struct TaskFileHash
{
    bool ok = false;
    QByteArray sha256;
    QString error;
};

TaskFileHash hashTaskFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {false, QByteArray(),
                QStringLiteral("не удалось открыть файл: ") + file.errorString()};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) {
        return {false, QByteArray(), QStringLiteral("не удалось прочитать файл")};
    }
    return {true, hash.result().toHex(), QString()};
}

} // namespace

TaskDialog::TaskDialog(ApiClient *api, const QString &chatId,
                       const QString &sourceMessageId,
                       const QString &assigneeId,
                       const QString &assigneeName, QWidget *parent)
    : QDialog(parent)
    , m_api(api)
    , m_chatId(chatId)
    , m_sourceMessageId(sourceMessageId)
    , m_assigneeId(assigneeId)
    , m_assigneeName(assigneeName)
    , m_requestId(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    setWindowTitle(QStringLiteral("Создать задание"));
    setModal(true);
    resize(560, 680);
    setupUi();

    connect(m_api, &ApiClient::taskCreated, this,
            [this](const QString &requestId, const Task &, const Message &,
                   qint64) {
                if (!m_submitting || requestId != m_requestId) {
                    return;
                }
                accept();
            });
    connect(m_api, &ApiClient::requestFailedDetailed, this,
            [this](const QString &operation, const QString &message,
                   const QString &, int) {
                if (!m_submitting
                    || operation != QStringLiteral("createTask")) {
                    return;
                }
                setSubmitting(false);
                showError(message);
            });
    connect(m_api, &ApiClient::unauthorized, this, [this](const QString &) {
        if (!m_submitting) {
            return;
        }
        setSubmitting(false);
        showError(QStringLiteral("Сессия истекла. Войдите снова и повторите."));
    });

    connect(m_api, &ApiClient::uploadStarted, this,
            [this](const QString &localId, const UploadSession &session) {
                TaskUpload *upload = findUpload(localId);
                if (!upload || upload->canceled) {
                    return;
                }
                upload->uploadId = session.id;
                upload->chunkSize = session.chunkSize;
                upload->inFlight = false;
                updateAttachmentList();
                uploadNextChunk(localId);
            });
    connect(m_api, &ApiClient::uploadChunkAccepted, this,
            [this](const QString &localId, const QString &, qint64 received) {
                TaskUpload *upload = findUpload(localId);
                if (!upload || upload->canceled || upload->failed) {
                    return;
                }
                upload->inFlight = false;
                upload->sentBytes = qMax(upload->sentBytes, received);
                if (upload->sentBytes >= upload->size) {
                    m_api->completeUpload(upload->localId, upload->uploadId,
                                          upload->sha256);
                } else {
                    uploadNextChunk(localId);
                }
                updateAttachmentList();
            });
    connect(m_api, &ApiClient::uploadCompleted, this,
            [this](const QString &localId, const UploadSession &,
                   const Attachment &attachment) {
                TaskUpload *upload = findUpload(localId);
                if (!upload || upload->canceled) {
                    return;
                }
                upload->ready = attachment.isValid();
                upload->failed = !upload->ready;
                upload->inFlight = false;
                upload->attachment = attachment;
                if (!upload->ready) {
                    upload->error = QStringLiteral("сервер не вернул вложение");
                }
                updateAttachmentList();
                updateSubmitState();
            });
    connect(m_api, &ApiClient::uploadFailed, this,
            [this](const QString &localId, const QString &,
                   const QString &message, const QString &, bool) {
                TaskUpload *upload = findUpload(localId);
                if (!upload || upload->canceled) {
                    return;
                }
                upload->failed = true;
                upload->inFlight = false;
                upload->error = message;
                updateAttachmentList();
                updateSubmitState();
            });
}

void TaskDialog::setupUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 16, 18, 14);
    layout->setSpacing(9);

    auto *heading = new QLabel(QStringLiteral("Новое задание"), this);
    heading->setStyleSheet(QStringLiteral("font-size: 18px; font-weight: 600;"));
    layout->addWidget(heading);

    auto *hint = new QLabel(
        QStringLiteral("Карточка задания появится в чате. Исполнитель получает "
                       "уведомление; сервер проверит право и контекст."),
        this);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: palette(text);"));
    layout->addWidget(hint);

    auto *assigneeRow = new QHBoxLayout;
    auto *assigneeLabel = new QLabel(QStringLiteral("Исполнитель:"), this);
    assigneeLabel->setMinimumWidth(110);
    assigneeRow->addWidget(assigneeLabel);
    m_assigneeEdit = new QLineEdit(this);
    m_assigneeEdit->setObjectName(QStringLiteral("taskAssigneeEdit"));
    m_assigneeEdit->setReadOnly(true);
    m_assigneeEdit->setText(m_assigneeName.isEmpty()
                                ? QStringLiteral("не определён")
                                : m_assigneeName);
    m_assigneeEdit->setToolTip(
        QStringLiteral("Определяется автоматически: автор сообщения, "
                       "собеседник в личном чате или выбранный сотрудник."));
    assigneeRow->addWidget(m_assigneeEdit, 1);
    layout->addLayout(assigneeRow);

    m_titleEdit = new QLineEdit(this);
    m_titleEdit->setObjectName(QStringLiteral("taskTitleEdit"));
    m_titleEdit->setPlaceholderText(
        QStringLiteral("Заголовок задания (обязательно, до %1 символов)")
            .arg(TaskRules::kTitleMaxLength));
    m_titleEdit->setMaxLength(TaskRules::kTitleMaxLength);
    layout->addWidget(m_titleEdit);

    m_descriptionEdit = new QPlainTextEdit(this);
    m_descriptionEdit->setObjectName(QStringLiteral("taskDescriptionEdit"));
    m_descriptionEdit->setPlaceholderText(
        QStringLiteral("Описание (необязательно)"));
    m_descriptionEdit->setMaximumHeight(100);
    layout->addWidget(m_descriptionEdit);

    auto *priorityBox = new QFrame(this);
    priorityBox->setObjectName(QStringLiteral("taskPriorityBox"));
    priorityBox->setFrameShape(QFrame::StyledPanel);
    auto *priorityLayout = new QVBoxLayout(priorityBox);
    priorityLayout->setContentsMargins(10, 8, 10, 8);
    priorityLayout->setSpacing(5);
    auto *priorityTitle = new QLabel(QStringLiteral("Приоритет"), priorityBox);
    priorityTitle->setStyleSheet(QStringLiteral("font-weight: 600;"));
    priorityLayout->addWidget(priorityTitle);

    auto *priorityGroup = new QButtonGroup(this);
    m_normalRadio = new QRadioButton(QStringLiteral("Обычное"), priorityBox);
    m_normalRadio->setObjectName(QStringLiteral("taskPriorityNormal"));
    m_normalRadio->setAccessibleName(QStringLiteral("Приоритет: Обычное"));
    m_deadlineRadio = new QRadioButton(QStringLiteral("К сроку"), priorityBox);
    m_deadlineRadio->setObjectName(QStringLiteral("taskPriorityDeadline"));
    m_deadlineRadio->setAccessibleName(QStringLiteral("Приоритет: К сроку"));
    m_urgentRadio = new QRadioButton(QStringLiteral("Срочно"), priorityBox);
    m_urgentRadio->setObjectName(QStringLiteral("taskPriorityUrgent"));
    m_urgentRadio->setAccessibleName(QStringLiteral("Приоритет: Срочно"));
    priorityGroup->addButton(m_normalRadio);
    priorityGroup->addButton(m_deadlineRadio);
    priorityGroup->addButton(m_urgentRadio);
    m_normalRadio->setChecked(true);
    priorityBox->setStyleSheet(QStringLiteral(
        "QRadioButton#taskPriorityNormal { color: palette(text); font-weight: 500; }"
        "QRadioButton#taskPriorityNormal::indicator { width: 15px; height: 15px;"
        " border: 2px solid #7A7A7A; border-radius: 8px; background: white; }"
        "QRadioButton#taskPriorityNormal::indicator:checked {"
        " background: #7A7A7A; border-color: palette(text); }"
        "QRadioButton#taskPriorityDeadline { color: #FFB74D; font-weight: 600; }"
        "QRadioButton#taskPriorityDeadline::indicator { width: 15px; height: 15px;"
        " border: 2px solid #D4A017; border-radius: 8px; background: white; }"
        "QRadioButton#taskPriorityDeadline::indicator:checked {"
        " background: #D4A017; border-color: #FFB74D; }"
        "QRadioButton#taskPriorityUrgent { color: #EF5350; font-weight: 600; }"
        "QRadioButton#taskPriorityUrgent::indicator { width: 15px; height: 15px;"
        " border: 2px solid #C62828; border-radius: 8px; background: white; }"
        "QRadioButton#taskPriorityUrgent::indicator:checked {"
        " background: #C62828; border-color: #8E1B15; }"));
    priorityLayout->addWidget(m_normalRadio);
    priorityLayout->addWidget(m_deadlineRadio);
    priorityLayout->addWidget(m_urgentRadio);
    layout->addWidget(priorityBox);

    auto *dueRow = new QHBoxLayout;
    auto *dueLabel = new QLabel(QStringLiteral("Срок:"), this);
    dueLabel->setMinimumWidth(110);
    dueRow->addWidget(dueLabel);
    m_dueEdit = new QDateEdit(this);
    m_dueEdit->setObjectName(QStringLiteral("taskDueDateEdit"));
    m_dueEdit->setCalendarPopup(true);
    m_dueEdit->setDisplayFormat(QStringLiteral("dd.MM.yyyy"));
    m_dueEdit->setDate(QDate::currentDate());
    m_dueEdit->setMinimumDate(QDate::currentDate());
    m_dueEdit->setEnabled(false);
    dueRow->addWidget(m_dueEdit);
    m_dueHint = new QLabel(
        QStringLiteral("только для «К сроку», не в прошлом"), this);
    m_dueHint->setStyleSheet(
        QStringLiteral("color: palette(text); font-size: 10px;"));
    dueRow->addWidget(m_dueHint, 1);
    layout->addLayout(dueRow);

    auto *attachmentHeader = new QHBoxLayout;
    m_attachButton = new QPushButton(QStringLiteral("Прикрепить"), this);
    m_attachButton->setObjectName(QStringLiteral("taskAttachButton"));
    m_attachButton->setToolTip(
        QStringLiteral("Прикрепить файлы к заданию (до 10)"));
    attachmentHeader->addWidget(m_attachButton);
    m_removeAttachmentButton = new QPushButton(
        QStringLiteral("Убрать файл"), this);
    m_removeAttachmentButton->setObjectName(
        QStringLiteral("taskRemoveAttachmentButton"));
    m_removeAttachmentButton->setEnabled(false);
    attachmentHeader->addWidget(m_removeAttachmentButton);
    attachmentHeader->addStretch(1);
    layout->addLayout(attachmentHeader);

    m_attachmentsList = new QListWidget(this);
    m_attachmentsList->setObjectName(QStringLiteral("taskAttachmentsList"));
    m_attachmentsList->setMaximumHeight(92);
    m_attachmentsList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_attachmentsList->hide();
    layout->addWidget(m_attachmentsList);

    m_attachmentsHint = new QLabel(
        QStringLiteral("Файлы задания проходят через upload API. Они не "
                       "защищены от автоочистки сервера."),
        this);
    m_attachmentsHint->setObjectName(QStringLiteral("taskAttachmentsHint"));
    m_attachmentsHint->setWordWrap(true);
    m_attachmentsHint->setStyleSheet(
        QStringLiteral("color: palette(text); font-size: 10px;"));
    layout->addWidget(m_attachmentsHint);

    m_errorLabel = new QLabel(this);
    m_errorLabel->setObjectName(QStringLiteral("taskFormError"));
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setStyleSheet(QStringLiteral("color: #EF5350;"));
    m_errorLabel->hide();
    layout->addWidget(m_errorLabel);

    layout->addStretch(1);

    auto *buttons = new QHBoxLayout;
    auto *security = new QLabel(
        QStringLiteral("Срок включительно, до конца дня по часовому поясу компании."),
        this);
    security->setWordWrap(true);
    security->setStyleSheet(QStringLiteral("color: palette(text); font-size: 10px;"));
    buttons->addWidget(security, 1);
    m_cancelButton = new QPushButton(QStringLiteral("Отмена"), this);
    m_issueButton = new QPushButton(QStringLiteral("Выдать"), this);
    m_issueButton->setObjectName(QStringLiteral("taskIssueButton"));
    m_issueButton->setDefault(true);
    buttons->addWidget(m_cancelButton);
    buttons->addWidget(m_issueButton);
    layout->addLayout(buttons);

    connect(m_cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_issueButton, &QPushButton::clicked, this, &TaskDialog::submit);
    connect(m_attachButton, &QPushButton::clicked, this, &TaskDialog::pickFiles);
    connect(m_removeAttachmentButton, &QPushButton::clicked, this, [this]() {
        const int row = m_attachmentsList->currentRow();
        if (row < 0 || row >= m_uploads.size()) {
            return;
        }
        TaskUpload &upload = m_uploads[row];
        if (!upload.uploadId.isEmpty()) {
            m_api->cancelUpload(upload.localId, upload.uploadId);
        }
        upload.canceled = true;
        m_uploads.removeAt(row);
        updateAttachmentList();
        updateSubmitState();
    });
    connect(m_attachmentsList, &QListWidget::currentRowChanged, this,
            [this](int row) {
                m_removeAttachmentButton->setEnabled(
                    row >= 0 && row < m_uploads.size());
            });
    connect(m_normalRadio, &QRadioButton::toggled, this,
            &TaskDialog::updatePriorityUi);
    connect(m_deadlineRadio, &QRadioButton::toggled, this,
            &TaskDialog::updatePriorityUi);
    connect(m_urgentRadio, &QRadioButton::toggled, this,
            &TaskDialog::updatePriorityUi);

    m_titleEdit->setFocus();
    updateSubmitState();
}

void TaskDialog::updatePriorityUi()
{
    const bool deadline = m_deadlineRadio->isChecked();
    m_dueEdit->setEnabled(deadline);
    if (deadline) {
        if (m_dueEdit->date() < QDate::currentDate()) {
            const QSignalBlocker blocker(m_dueEdit);
            m_dueEdit->setDate(QDate::currentDate());
        }
        m_dueHint->setText(
            QStringLiteral("дата включительно, не в прошлом"));
    } else {
        // normal/urgent: дата очищается и блокируется.
        const QSignalBlocker blocker(m_dueEdit);
        m_dueEdit->setDate(QDate::currentDate());
        m_dueHint->setText(QStringLiteral("дата не требуется"));
    }
}

QString TaskDialog::taskTitle() const
{
    return m_titleEdit ? m_titleEdit->text() : QString();
}

QString TaskDialog::taskDescription() const
{
    return m_descriptionEdit ? m_descriptionEdit->toPlainText() : QString();
}

QStringList TaskDialog::attachmentIds() const
{
    QStringList ids;
    for (const TaskUpload &upload : m_uploads) {
        if (upload.ready && upload.attachment.isValid()) {
            ids.append(upload.attachment.id);
        }
    }
    return ids;
}

int TaskDialog::attachmentCount() const
{
    return m_uploads.size();
}

void TaskDialog::attachFiles(const QStringList &paths)
{
    if (m_submitting || paths.isEmpty()) {
        return;
    }

    int remaining = 10 - m_uploads.size();
    if (remaining <= 0) {
        showError(QStringLiteral(
            "К заданию можно прикрепить не более 10 файлов."));
        return;
    }

    for (const QString &path : paths) {
        if (remaining <= 0) {
            break;
        }
        const QFileInfo info(path);
        if (!info.exists() || !info.isFile() || info.size() <= 0) {
            showError(QStringLiteral("Файл «%1» пуст или недоступен.")
                          .arg(info.fileName()));
            continue;
        }

        TaskUpload upload;
        upload.localId = QStringLiteral("taskdlg-")
            + QUuid::createUuid().toString(QUuid::WithoutBraces);
        upload.filePath = info.absoluteFilePath();
        upload.fileName = info.fileName();
        upload.size = info.size();
        upload.mime = QMimeDatabase().mimeTypeForFile(upload.filePath).name();
        if (upload.mime.isEmpty()) {
            upload.mime = QStringLiteral("application/octet-stream");
        }
        upload.hashing = true;
        m_uploads.append(upload);
        --remaining;

        const QString localId = upload.localId;
        auto *watcher = new QFutureWatcher<TaskFileHash>(this);
        connect(watcher, &QFutureWatcher<TaskFileHash>::finished, this,
                [this, watcher, localId]() {
                    const TaskFileHash result = watcher->result();
                    watcher->deleteLater();
                    TaskUpload *current = findUpload(localId);
                    if (!current || current->canceled) {
                        return;
                    }
                    current->hashing = false;
                    if (!result.ok) {
                        current->failed = true;
                        current->error = result.error;
                        updateAttachmentList();
                        updateSubmitState();
                        return;
                    }
                    current->sha256 = QString::fromLatin1(result.sha256);
                    startUpload(localId);
                });
        watcher->setFuture(QtConcurrent::run(
            [path = upload.filePath]() { return hashTaskFile(path); }));
    }

    updateAttachmentList();
    updateSubmitState();
}

TaskDialog::TaskUpload *TaskDialog::findUpload(const QString &localId)
{
    for (TaskUpload &upload : m_uploads) {
        if (upload.localId == localId) {
            return &upload;
        }
    }
    return nullptr;
}

void TaskDialog::startUpload(const QString &localId)
{
    TaskUpload *upload = findUpload(localId);
    if (!upload || upload->canceled || upload->sha256.isEmpty()) {
        return;
    }
    upload->failed = false;
    upload->error.clear();
    upload->sentBytes = 0;
    upload->inFlight = true;
    updateAttachmentList();
    m_api->startUpload(upload->fileName, upload->size, upload->sha256,
                      upload->mime, upload->localId);
}

void TaskDialog::uploadNextChunk(const QString &localId)
{
    TaskUpload *upload = findUpload(localId);
    if (!upload || upload->canceled || upload->failed
        || upload->uploadId.isEmpty()) {
        return;
    }

    if (upload->sentBytes >= upload->size) {
        upload->inFlight = true;
        updateAttachmentList();
        m_api->completeUpload(upload->localId, upload->uploadId,
                              upload->sha256);
        return;
    }

    const qint64 chunkSize = qBound<qint64>(
        qint64(1), upload->chunkSize > 0 ? upload->chunkSize
                                         : qint64(4 * 1024 * 1024),
        qint64(16 * 1024 * 1024));
    const qint64 remaining = upload->size - upload->sentBytes;
    const qint64 toRead = qMin(chunkSize, remaining);

    QFile file(upload->filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        upload->failed = true;
        upload->inFlight = false;
        upload->error = QStringLiteral("не удалось открыть файл: ")
            + file.errorString();
        updateAttachmentList();
        updateSubmitState();
        return;
    }
    if (!file.seek(upload->sentBytes)) {
        upload->failed = true;
        upload->inFlight = false;
        upload->error = QStringLiteral("не удалось прочитать файл");
        updateAttachmentList();
        updateSubmitState();
        return;
    }
    const QByteArray data = file.read(toRead);
    if (data.size() != toRead) {
        upload->failed = true;
        upload->inFlight = false;
        upload->error = QStringLiteral("файл изменился во время загрузки");
        updateAttachmentList();
        updateSubmitState();
        return;
    }

    upload->inFlight = true;
    updateAttachmentList();
    m_api->uploadChunk(upload->localId, upload->uploadId, upload->sentBytes,
                      data, upload->size);
}

int TaskDialog::pendingUploads() const
{
    int count = 0;
    for (const TaskUpload &upload : m_uploads) {
        if (!upload.canceled && !upload.ready && !upload.failed) {
            ++count;
        }
    }
    return count;
}

void TaskDialog::updateAttachmentList()
{
    if (!m_attachmentsList) {
        return;
    }

    const int selected = m_attachmentsList->currentRow();
    {
        const QSignalBlocker blocker(m_attachmentsList);
        m_attachmentsList->clear();
        for (const TaskUpload &upload : m_uploads) {
            QString status;
            if (upload.failed) {
                status = QStringLiteral("ошибка: ") + upload.error;
            } else if (upload.ready) {
                status = QStringLiteral("готово");
            } else if (upload.hashing) {
                status = QStringLiteral("подготовка…");
            } else {
                status = QStringLiteral("загрузка…");
            }
            auto *item = new QListWidgetItem(
                QStringLiteral("%1 — %2 — %3")
                    .arg(upload.fileName, formatByteSize(upload.size), status),
                m_attachmentsList);
            if (upload.failed) {
                item->setForeground(QColor(QStringLiteral("#B3261E")));
            } else if (upload.ready) {
                item->setForeground(QColor(QStringLiteral("#2E6B34")));
            }
        }
        if (selected >= 0 && selected < m_attachmentsList->count()) {
            m_attachmentsList->setCurrentRow(selected);
        }
    }

    const bool hasFiles = !m_uploads.isEmpty();
    m_attachmentsList->setVisible(hasFiles);
    if (m_attachmentsHint) {
        m_attachmentsHint->setVisible(true);
    }
    if (m_attachButton) {
        m_attachButton->setEnabled(!m_submitting && m_uploads.size() < 10);
    }
    if (m_removeAttachmentButton) {
        m_removeAttachmentButton->setEnabled(
            !m_submitting && m_attachmentsList->currentRow() >= 0);
    }
}

void TaskDialog::cancelUploads()
{
    for (TaskUpload &upload : m_uploads) {
        if (!upload.uploadId.isEmpty() && !upload.ready) {
            m_api->cancelUpload(upload.localId, upload.uploadId);
        }
        upload.canceled = true;
    }
}

void TaskDialog::pickFiles()
{
    if (m_submitting) {
        return;
    }
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Прикрепить файлы к заданию"), QString(),
        QStringLiteral("Все файлы (*)"));
    if (!paths.isEmpty()) {
        attachFiles(paths);
    }
}

QString TaskDialog::selectedPriority() const
{
    if (m_urgentRadio && m_urgentRadio->isChecked()) {
        return QStringLiteral("urgent");
    }
    if (m_deadlineRadio && m_deadlineRadio->isChecked()) {
        return QStringLiteral("deadline");
    }
    return QStringLiteral("normal");
}

QString TaskDialog::dueDate() const
{
    if (selectedPriority() != QStringLiteral("deadline") || !m_dueEdit) {
        return QString();
    }
    return m_dueEdit->date().toString(QStringLiteral("yyyy-MM-dd"));
}

QString TaskDialog::assigneeId() const
{
    return m_assigneeId;
}

QString TaskDialog::validationError(const QString &title,
                                    const QString &description,
                                    const QString &priority,
                                    const QString &dueDate,
                                    const QString &assigneeId)
{
    TaskRules::Draft draft;
    draft.title = title;
    draft.description = description;
    draft.priority = priority;
    draft.dueDate = dueDate;
    draft.assigneeId = assigneeId;
    return TaskRules::validateDraft(draft, QDate::currentDate());
}

void TaskDialog::submit()
{
    if (m_submitting) {
        return;
    }
    const QString error = validationError(taskTitle(), taskDescription(),
                                          selectedPriority(), dueDate(),
                                          m_assigneeId);
    if (!error.isEmpty()) {
        showError(error);
        return;
    }
    if (m_chatId.isEmpty()) {
        showError(QStringLiteral("Не выбран чат для карточки задания."));
        return;
    }
    if (pendingUploads() > 0) {
        showError(QStringLiteral(
            "Дождитесь окончания загрузки файлов или уберите их."));
        return;
    }

    m_errorLabel->hide();
    setSubmitting(true);
    m_api->createTask(m_chatId, m_sourceMessageId, m_assigneeId,
                      taskTitle().trimmed(), taskDescription(),
                      selectedPriority(), dueDate(), m_requestId,
                      attachmentIds());
}

void TaskDialog::setSubmitting(bool busy)
{
    m_submitting = busy;
    m_issueButton->setEnabled(!busy && pendingUploads() == 0);
    m_issueButton->setText(busy ? QStringLiteral("Выдача…")
                                : QStringLiteral("Выдать"));
    m_cancelButton->setEnabled(!busy);
    m_titleEdit->setEnabled(!busy);
    m_descriptionEdit->setEnabled(!busy);
    m_normalRadio->setEnabled(!busy);
    m_deadlineRadio->setEnabled(!busy);
    m_urgentRadio->setEnabled(!busy);
    m_dueEdit->setEnabled(!busy
                          && selectedPriority() == QStringLiteral("deadline"));
    if (m_attachButton) {
        m_attachButton->setEnabled(!busy && m_uploads.size() < 10);
    }
    if (m_removeAttachmentButton) {
        m_removeAttachmentButton->setEnabled(
            !busy && m_attachmentsList
            && m_attachmentsList->currentRow() >= 0);
    }
}

void TaskDialog::updateSubmitState()
{
    if (m_issueButton) {
        m_issueButton->setEnabled(!m_submitting && pendingUploads() == 0);
    }
    updateAttachmentList();
}

void TaskDialog::showError(const QString &message)
{
    m_errorLabel->setText(message.isEmpty()
                              ? QStringLiteral("Не удалось выдать задание.")
                              : message);
    m_errorLabel->show();
}

void TaskDialog::reject()
{
    if (m_submitting) {
        return;
    }
    if (!m_rejecting) {
        m_rejecting = true;
        cancelUploads();
    }
    QDialog::reject();
}
