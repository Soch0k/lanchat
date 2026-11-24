#include "taskdialog.h"

#include "apiclient.h"
#include "taskutils.h"

#include <QButtonGroup>
#include <QDate>
#include <QDateEdit>
#include <QDialogButtonBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QUuid>
#include <QVBoxLayout>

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
    resize(520, 540);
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
    hint->setStyleSheet(QStringLiteral("color: palette(mid);"));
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
    priorityBox->setFrameShape(QFrame::StyledPanel);
    auto *priorityLayout = new QVBoxLayout(priorityBox);
    priorityLayout->setContentsMargins(10, 8, 10, 8);
    priorityLayout->setSpacing(5);
    auto *priorityTitle = new QLabel(QStringLiteral("Приоритет"), priorityBox);
    priorityTitle->setStyleSheet(QStringLiteral("font-weight: 600;"));
    priorityLayout->addWidget(priorityTitle);

    auto *priorityGroup = new QButtonGroup(this);
    m_normalRadio = new QRadioButton(QStringLiteral("Обычное — серое, без срока"),
                                     priorityBox);
    m_normalRadio->setObjectName(QStringLiteral("taskPriorityNormal"));
    m_deadlineRadio = new QRadioButton(
        QStringLiteral("К сроку — жёлтое, с датой"), priorityBox);
    m_deadlineRadio->setObjectName(QStringLiteral("taskPriorityDeadline"));
    m_urgentRadio = new QRadioButton(
        QStringLiteral("Срочно — красное, дата не нужна"), priorityBox);
    m_urgentRadio->setObjectName(QStringLiteral("taskPriorityUrgent"));
    priorityGroup->addButton(m_normalRadio);
    priorityGroup->addButton(m_deadlineRadio);
    priorityGroup->addButton(m_urgentRadio);
    m_normalRadio->setChecked(true);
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
        QStringLiteral("color: palette(mid); font-size: 10px;"));
    dueRow->addWidget(m_dueHint, 1);
    layout->addLayout(dueRow);

    m_errorLabel = new QLabel(this);
    m_errorLabel->setObjectName(QStringLiteral("taskFormError"));
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setStyleSheet(QStringLiteral("color: #B3261E;"));
    m_errorLabel->hide();
    layout->addWidget(m_errorLabel);

    layout->addStretch(1);

    auto *buttons = new QHBoxLayout;
    auto *security = new QLabel(
        QStringLiteral("Срок включительно, до конца дня по часовому поясу компании."),
        this);
    security->setWordWrap(true);
    security->setStyleSheet(QStringLiteral("color: palette(mid); font-size: 10px;"));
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
    connect(m_normalRadio, &QRadioButton::toggled, this,
            &TaskDialog::updatePriorityUi);
    connect(m_deadlineRadio, &QRadioButton::toggled, this,
            &TaskDialog::updatePriorityUi);
    connect(m_urgentRadio, &QRadioButton::toggled, this,
            &TaskDialog::updatePriorityUi);

    m_titleEdit->setFocus();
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

    m_errorLabel->hide();
    setSubmitting(true);
    m_api->createTask(m_chatId, m_sourceMessageId, m_assigneeId,
                      taskTitle().trimmed(), taskDescription(),
                      selectedPriority(), dueDate(), m_requestId);
}

void TaskDialog::setSubmitting(bool busy)
{
    m_submitting = busy;
    m_issueButton->setEnabled(!busy);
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
    QDialog::reject();
}
