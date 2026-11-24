#include "apiclient.h"
#include "models.h"
#include "rdpcontroller.h"
#include "taskdialog.h"
#include "taskspage.h"
#include "taskutils.h"

#include <QDate>
#include <QDateEdit>
#include <QDateTime>
#include <QFile>
#include <QFrame>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSharedPointer>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

namespace {

QString isoNow()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

QJsonObject taskJson(const QString &status = QStringLiteral("new"),
                     const QString &priority = QStringLiteral("deadline"))
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("task-1")},
        {QStringLiteral("chat_id"), QStringLiteral("chat-1")},
        {QStringLiteral("source_message_id"), QStringLiteral("msg-1")},
        {QStringLiteral("creator_id"), QStringLiteral("user-1")},
        {QStringLiteral("assignee_id"), QStringLiteral("user-2")},
        {QStringLiteral("title"), QStringLiteral("Подготовить отчёт")},
        {QStringLiteral("description"), QStringLiteral("Квартальный отчёт")},
        {QStringLiteral("priority"), priority},
        {QStringLiteral("due_date"),
         priority == QStringLiteral("deadline")
             ? QDate::currentDate().addDays(3).toString(QStringLiteral("yyyy-MM-dd"))
             : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("status"), status},
        {QStringLiteral("created_at"), isoNow()},
        {QStringLiteral("updated_at"), isoNow()},
        {QStringLiteral("completed_at"), QJsonValue(QJsonValue::Null)},
        {QStringLiteral("cancelled_at"), QJsonValue(QJsonValue::Null)},
        {QStringLiteral("overdue"), false},
        {QStringLiteral("task_card_message_id"), QStringLiteral("msg-task-1")},
        {QStringLiteral("attachments"), QJsonArray()},
        {QStringLiteral("last_event_seq"), 10},
    };
}

QJsonObject taskMessageJson()
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("msg-task-1")},
        {QStringLiteral("chat_id"), QStringLiteral("chat-1")},
        {QStringLiteral("seq"), 10},
        {QStringLiteral("sender_id"), QStringLiteral("user-1")},
        {QStringLiteral("type"), QStringLiteral("task")},
        {QStringLiteral("text"), QString()},
        {QStringLiteral("task_id"), QStringLiteral("task-1")},
        {QStringLiteral("task"), taskJson()},
        {QStringLiteral("attachments"), QJsonArray()},
        {QStringLiteral("created_at"), isoNow()},
    };
}

class TasksMockServer
{
public:
    bool start()
    {
        QObject::connect(&m_server, &QTcpServer::newConnection, &m_server,
                         [this]() {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                auto buffer = QSharedPointer<QByteArray>::create();
                QObject::connect(socket, &QTcpSocket::readyRead, socket,
                                 [this, socket, buffer]() {
                    if (socket->property("handled").toBool()) {
                        socket->readAll();
                        return;
                    }
                    buffer->append(socket->readAll());
                    const int headerEnd = buffer->indexOf("\r\n\r\n");
                    if (headerEnd < 0) {
                        return;
                    }
                    const QByteArray header = buffer->left(headerEnd);
                    const QList<QByteArray> lines = header.split('\n');
                    if (lines.isEmpty()) {
                        return;
                    }
                    const QList<QByteArray> requestLine =
                        lines.first().trimmed().split(' ');
                    if (requestLine.size() < 2) {
                        return;
                    }
                    QHash<QByteArray, QByteArray> headers;
                    for (int index = 1; index < lines.size(); ++index) {
                        const QByteArray line = lines.at(index).trimmed();
                        const int colon = line.indexOf(':');
                        if (colon > 0) {
                            headers.insert(line.left(colon).trimmed().toLower(),
                                           line.mid(colon + 1).trimmed());
                        }
                    }
                    const int contentLength =
                        headers.value("content-length").toInt();
                    if (buffer->size() < headerEnd + 4 + contentLength) {
                        return;
                    }
                    const QByteArray body =
                        buffer->mid(headerEnd + 4, contentLength);
                    socket->setProperty("handled", true);
                    handleRequest(socket, requestLine.at(0),
                                  requestLine.at(1), headers, body);
                });
                QObject::connect(socket, &QTcpSocket::disconnected, socket,
                                 &QObject::deleteLater);
            }
        });
        return m_server.listen(QHostAddress::LocalHost, 0);
    }

    quint16 port() const { return m_server.serverPort(); }

    QByteArray lastTaskQuery;
    QByteArray lastCreateBody;
    QByteArray lastCreateIdempotency;
    QByteArray lastStatusBody;
    QByteArray lastCancelBody;
    QByteArray lastReopenBody;
    QByteArray lastPatchBody;
    QByteArray lastAuditBody;

private:
    void respond(QTcpSocket *socket, int status, const QByteArray &body,
                 const QByteArray &contentType = "application/json")
    {
        QByteArray reason;
        switch (status) {
        case 200: reason = "OK"; break;
        case 201: reason = "Created"; break;
        case 204: reason = "No Content"; break;
        case 400: reason = "Bad Request"; break;
        case 401: reason = "Unauthorized"; break;
        case 404: reason = "Not Found"; break;
        case 409: reason = "Conflict"; break;
        case 422: reason = "Unprocessable Entity"; break;
        default: reason = "Error"; break;
        }
        QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + " "
            + reason + "\r\n";
        response += "Content-Length: " + QByteArray::number(body.size())
            + "\r\n";
        response += "Connection: close\r\n";
        if (!contentType.isEmpty()) {
            response += "Content-Type: " + contentType + "\r\n";
        }
        response += "\r\n";
        response += body;
        socket->write(response);
        socket->disconnectFromHost();
    }

    void respondJson(QTcpSocket *socket, int status, const QJsonObject &object)
    {
        respond(socket, status,
                QJsonDocument(object).toJson(QJsonDocument::Compact));
    }

    void respondError(QTcpSocket *socket, int status, const QString &code,
                      const QString &message)
    {
        respondJson(socket, status,
                    QJsonObject{
                        {QStringLiteral("code"), code},
                        {QStringLiteral("message"), message},
                        {QStringLiteral("details"), QJsonObject()},
                        {QStringLiteral("request_id"), QStringLiteral("test")},
                    });
    }

    void handleRequest(QTcpSocket *socket, const QByteArray &method,
                       const QByteArray &rawTarget,
                       const QHash<QByteArray, QByteArray> &headers,
                       const QByteArray &body)
    {
        const int queryIndex = rawTarget.indexOf('?');
        const QByteArray path = queryIndex >= 0 ? rawTarget.left(queryIndex)
                                                : rawTarget;
        const QJsonObject payload = QJsonDocument::fromJson(body).object();

        if (method == "POST" && path == "/api/v1/auth/login") {
            respondJson(socket, 200,
                        QJsonObject{
                            {QStringLiteral("access_token"),
                             QStringLiteral("test-access")},
                            {QStringLiteral("refresh_token"),
                             QStringLiteral("test-refresh")},
                            {QStringLiteral("access_expires_in"), 3600},
                            {QStringLiteral("user"),
                             QJsonObject{
                                 {QStringLiteral("id"), QStringLiteral("user-1")},
                                 {QStringLiteral("username"),
                                  QStringLiteral("manager")},
                                 {QStringLiteral("full_name"),
                                  QStringLiteral("Тестовый руководитель")},
                             }},
                            {QStringLiteral("server"), QJsonObject{}},
                        });
            return;
        }

        if (method == "GET" && path == "/api/v1/tasks") {
            lastTaskQuery = rawTarget;
            respondJson(socket, 200,
                        QJsonObject{
                            {QStringLiteral("items"), QJsonArray{taskJson()}},
                            {QStringLiteral("has_more"), false},
                            {QStringLiteral("next_cursor"), QString()},
                        });
            return;
        }

        if (method == "GET" && path == "/api/v1/users") {
            respondJson(socket, 200,
                        QJsonObject{
                            {QStringLiteral("items"),
                             QJsonArray{QJsonObject{
                                 {QStringLiteral("id"), QStringLiteral("user-2")},
                                 {QStringLiteral("username"),
                                  QStringLiteral("ivan")},
                                 {QStringLiteral("full_name"),
                                  QStringLiteral("Иван Петров")},
                                 {QStringLiteral("role"),
                                  QStringLiteral("employee")},
                             }}},
                            {QStringLiteral("has_more"), false},
                        });
            return;
        }

        if (method == "POST" && path == "/api/v1/tasks") {
            lastCreateBody = body;
            lastCreateIdempotency = headers.value("idempotency-key");
            respondJson(socket, 201,
                        QJsonObject{
                            {QStringLiteral("task"), taskJson()},
                            {QStringLiteral("message"), taskMessageJson()},
                            {QStringLiteral("seq"), 10},
                        });
            return;
        }

        if (method == "POST" && path == "/api/v1/uploads") {
            const qint64 size = static_cast<qint64>(
                payload.value(QStringLiteral("size")).toDouble());
            respondJson(
                socket, 201,
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("task-up")},
                    {QStringLiteral("user_id"), QStringLiteral("user-1")},
                    {QStringLiteral("filename"),
                     payload.value(QStringLiteral("filename")).toString()},
                    {QStringLiteral("size"), static_cast<double>(size)},
                    {QStringLiteral("sha256"),
                     payload.value(QStringLiteral("sha256")).toString()},
                    {QStringLiteral("mime"),
                     payload.value(QStringLiteral("mime")).toString()},
                    {QStringLiteral("chunk_size"), 4},
                    {QStringLiteral("received_bytes"), 0},
                    {QStringLiteral("reserved_bytes"),
                     static_cast<double>(size)},
                    {QStringLiteral("status"), QStringLiteral("active")},
                    {QStringLiteral("created_at"), isoNow()},
                });
            return;
        }

        if (method == "PUT" && path == "/api/v1/uploads/task-up") {
            respond(socket, 204, QByteArray(), QByteArray());
            return;
        }

        if (method == "POST"
            && path == "/api/v1/uploads/task-up/complete") {
            respondJson(
                socket, 200,
                QJsonObject{
                    {QStringLiteral("upload"),
                     QJsonObject{
                         {QStringLiteral("id"), QStringLiteral("task-up")},
                         {QStringLiteral("status"),
                          QStringLiteral("completed")},
                         {QStringLiteral("attachment_id"),
                          QStringLiteral("att-task-1")},
                     }},
                    {QStringLiteral("attachment"),
                     QJsonObject{
                         {QStringLiteral("id"),
                          QStringLiteral("att-task-1")},
                         {QStringLiteral("filename"),
                          QStringLiteral("task.txt")},
                         {QStringLiteral("mime"),
                          QStringLiteral("text/plain")},
                         {QStringLiteral("size"), 8},
                         {QStringLiteral("sha256"),
                          QString(64, QLatin1Char('c'))},
                         {QStringLiteral("kind"), QStringLiteral("file")},
                         {QStringLiteral("created_at"), isoNow()},
                         {QStringLiteral("protected"), false},
                     }},
                });
            return;
        }

        if (method == "PATCH" && path == "/api/v1/tasks/task-1") {
            lastPatchBody = body;
            respondJson(socket, 200, taskJson());
            return;
        }

        if (method == "POST" && path == "/api/v1/tasks/task-1/status") {
            lastStatusBody = body;
            const QString status =
                payload.value(QStringLiteral("status")).toString();
            respondJson(socket, 200, taskJson(status));
            return;
        }

        if (method == "POST" && path == "/api/v1/tasks/task-1/cancel") {
            lastCancelBody = body;
            QJsonObject task = taskJson(QStringLiteral("cancelled"));
            task.insert(QStringLiteral("cancelled_at"), isoNow());
            respondJson(socket, 200, task);
            return;
        }

        if (method == "POST" && path == "/api/v1/tasks/task-1/reopen") {
            lastReopenBody = body;
            respondJson(socket, 200, taskJson(QStringLiteral("in_progress")));
            return;
        }

        if (method == "GET"
            && path == "/api/v1/admin/users/user-2/support") {
            respondJson(socket, 200,
                        QJsonObject{
                            {QStringLiteral("user_id"), QStringLiteral("user-2")},
                            {QStringLiteral("full_name"),
                             QStringLiteral("Иван Петров")},
                            {QStringLiteral("rdp_host"),
                             QStringLiteral("192.168.1.50")},
                            {QStringLiteral("rdp_port"), 3390},
                            {QStringLiteral("rdp_enabled"), true},
                            {QStringLiteral("available"), true},
                            {QStringLiteral("hostname"),
                             QStringLiteral("WS-042")},
                            {QStringLiteral("last_ip"),
                             QStringLiteral("192.168.1.50")},
                            {QStringLiteral("instructions"),
                             QStringLiteral("Включите RDP в Windows.")},
                            {QStringLiteral("audit_required"), true},
                        });
            return;
        }

        if (method == "GET"
            && path == "/api/v1/admin/users/user-3/support") {
            respondJson(socket, 200,
                        QJsonObject{
                            {QStringLiteral("user_id"), QStringLiteral("user-3")},
                            {QStringLiteral("full_name"),
                             QStringLiteral("Пётр Сидоров")},
                            {QStringLiteral("rdp_host"),
                             QJsonValue(QJsonValue::Null)},
                            {QStringLiteral("rdp_port"), 3389},
                            {QStringLiteral("rdp_enabled"), false},
                            {QStringLiteral("available"), false},
                            {QStringLiteral("instructions"),
                             QStringLiteral("RDP не разрешён.")},
                            {QStringLiteral("audit_required"), true},
                        });
            return;
        }

        if (method == "POST"
            && path == "/api/v1/admin/users/user-2/rdp-audit") {
            lastAuditBody = body;
            respondJson(socket, 201,
                        QJsonObject{
                            {QStringLiteral("id"), QStringLiteral("audit-1")},
                            {QStringLiteral("actor_id"),
                             QStringLiteral("user-1")},
                            {QStringLiteral("target_user_id"),
                             QStringLiteral("user-2")},
                            {QStringLiteral("host"),
                             QStringLiteral("192.168.1.50")},
                            {QStringLiteral("port"), 3390},
                            {QStringLiteral("client"),
                             QStringLiteral("linux_xfreerdp")},
                            {QStringLiteral("started_at"), isoNow()},
                        });
            return;
        }

        if (method == "POST"
            && path == "/api/v1/admin/users/user-3/rdp-audit") {
            respondError(socket, 409, QStringLiteral("RDP_DISABLED"),
                         QStringLiteral("RDP не разрешён пользователем"));
            return;
        }

        respondError(socket, 404, QStringLiteral("NOT_FOUND"),
                     QStringLiteral("Не найдено"));
    }

    QTcpServer m_server;
};

} // namespace

class TasksTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qRegisterMetaType<Task>();
        qRegisterMetaType<QVector<Task>>();
        qRegisterMetaType<Message>();
        QVERIFY(m_server.start());
        m_api = new ApiClient(this);
        QVERIFY(m_api->setServerUrl(
            QStringLiteral("http://127.0.0.1:%1").arg(m_server.port())));
        m_api->setTimeoutMs(5000);

        QSignalSpy loginSpy(m_api, &ApiClient::loginSucceeded);
        m_api->login(QStringLiteral("manager"), QStringLiteral("secret"));
        QTRY_COMPARE_WITH_TIMEOUT(loginSpy.count(), 1, 5000);
        QVERIFY(m_api->hasSession());
    }

    void cleanupTestCase()
    {
        delete m_api;
        m_api = nullptr;
    }

    void taskRulesPriorityValidationAndOverdue()
    {
        TaskRules::Draft draft;
        draft.title = QStringLiteral("Подготовить отчёт");
        draft.assigneeId = QStringLiteral("user-2");
        draft.priority = QStringLiteral("deadline");
        draft.dueDate = QDate::currentDate().addDays(1)
                            .toString(QStringLiteral("yyyy-MM-dd"));
        QVERIFY(TaskRules::validateDraft(draft).isEmpty());

        draft.dueDate.clear();
        QVERIFY(TaskRules::validateDraft(draft).contains(
            QStringLiteral("дату")));
        draft.dueDate = QStringLiteral("2020-01-01");
        QVERIFY(TaskRules::validateDraft(draft).contains(
            QStringLiteral("прошлом")));

        draft.title.clear();
        QVERIFY(!TaskRules::validateDraft(draft).isEmpty());
        draft.title = QStringLiteral("Задача");
        draft.priority = QStringLiteral("urgent");
        draft.dueDate = QStringLiteral("2026-12-01");
        QVERIFY(TaskRules::validateDraft(draft).contains(
            QStringLiteral("дата")));
        draft.priority = QStringLiteral("normal");
        QVERIFY(!TaskRules::validateDraft(draft).isEmpty());

        draft.priority = QStringLiteral("deadline");
        draft.dueDate = QStringLiteral("2026-12-01");
        draft.assigneeId.clear();
        QVERIFY(TaskRules::validateDraft(draft).contains(
            QStringLiteral("исполнителя")));

        QCOMPARE(TaskRules::dueDateForPriorityChange(
                     QStringLiteral("urgent"), QStringLiteral("2026-12-01")),
                 QString());
        QCOMPARE(TaskRules::dueDateForPriorityChange(
                     QStringLiteral("normal"), QStringLiteral("2026-12-01")),
                 QString());
        QCOMPARE(TaskRules::dueDateForPriorityChange(
                     QStringLiteral("deadline"), QStringLiteral("2026-12-01")),
                 QStringLiteral("2026-12-01"));

        QCOMPARE(TaskRules::priorityLabel(QStringLiteral("normal")),
                 QStringLiteral("Обычное"));
        QCOMPARE(TaskRules::priorityLabel(QStringLiteral("deadline")),
                 QStringLiteral("К сроку"));
        QCOMPARE(TaskRules::priorityLabel(QStringLiteral("urgent")),
                 QStringLiteral("Срочно"));
        QVERIFY(TaskRules::priorityColor(QStringLiteral("normal"))
                != TaskRules::priorityColor(QStringLiteral("deadline")));
        QVERIFY(TaskRules::priorityColor(QStringLiteral("deadline"))
                != TaskRules::priorityColor(QStringLiteral("urgent")));

        const QDate today = QDate::currentDate();
        QVERIFY(TaskRules::isOverdue(QStringLiteral("2020-01-01"),
                                     QStringLiteral("new"), today));
        QVERIFY(!TaskRules::isOverdue(QStringLiteral("2020-01-01"),
                                      QStringLiteral("done"), today));
        QVERIFY(!TaskRules::isOverdue(QStringLiteral("2020-01-01"),
                                      QStringLiteral("cancelled"), today));
        QVERIFY(!TaskRules::isOverdue(
            today.toString(QStringLiteral("yyyy-MM-dd")),
            QStringLiteral("new"), today));

        const Task parsed = Task::fromJson(taskJson());
        QVERIFY(parsed.isValid());
        QCOMPARE(parsed.id, QStringLiteral("task-1"));
        QCOMPARE(parsed.chatId, QStringLiteral("chat-1"));
        QCOMPARE(parsed.assigneeId, QStringLiteral("user-2"));
        QCOMPARE(parsed.priority, QStringLiteral("deadline"));
        QCOMPARE(parsed.status, QStringLiteral("new"));
        QVERIFY(!parsed.isTerminal());

        const QJsonObject eventJson{
            {QStringLiteral("id"), QStringLiteral("event-1")},
            {QStringLiteral("task_id"), QStringLiteral("task-1")},
            {QStringLiteral("actor_id"), QStringLiteral("user-1")},
            {QStringLiteral("type"), QStringLiteral("status_changed")},
            {QStringLiteral("payload"),
             QJsonObject{{QStringLiteral("status"),
                          QStringLiteral("in_progress")}}},
            {QStringLiteral("created_at"), isoNow()},
        };
        const TaskEvent event = TaskEvent::fromJson(eventJson);
        QVERIFY(event.isValid());
        QCOMPARE(event.taskId, QStringLiteral("task-1"));
        QCOMPARE(event.type, QStringLiteral("status_changed"));
        QVERIFY(event.createdAtMs > 0);
        QJsonObject withEvent = taskJson();
        withEvent.insert(QStringLiteral("events"),
                         QJsonArray{eventJson});
        const Task parsedWithEvent = Task::fromJson(withEvent);
        QCOMPARE(parsedWithEvent.events.size(), 1);
        QCOMPARE(parsedWithEvent.events.first().type,
                 QStringLiteral("status_changed"));
        QCOMPARE(TaskRules::eventTypeLabel(QStringLiteral("status_changed")),
                 QStringLiteral("Статус изменён"));

        QJsonObject overdueJson = taskJson();
        overdueJson.insert(QStringLiteral("due_date"),
                           QStringLiteral("2020-01-01"));
        overdueJson.insert(QStringLiteral("overdue"), false);
        const Task overdue = Task::fromJson(overdueJson);
        QVERIFY(TaskRules::isTaskOverdue(overdue));
        QJsonObject overdueDoneJson = overdueJson;
        overdueDoneJson.insert(QStringLiteral("status"),
                               QStringLiteral("done"));
        overdueDoneJson.insert(QStringLiteral("overdue"), true);
        QVERIFY(!TaskRules::isTaskOverdue(
            Task::fromJson(overdueDoneJson)));
    }

    void taskDialogPriorityAndDateBehaviour()
    {
        TaskDialog dialog(m_api, QStringLiteral("chat-1"),
                          QStringLiteral("msg-1"), QStringLiteral("user-2"),
                          QStringLiteral("Иван Петров"), nullptr);
        auto *title = dialog.findChild<QLineEdit *>(
            QStringLiteral("taskTitleEdit"));
        auto *normal = dialog.findChild<QRadioButton *>(
            QStringLiteral("taskPriorityNormal"));
        auto *deadline = dialog.findChild<QRadioButton *>(
            QStringLiteral("taskPriorityDeadline"));
        auto *urgent = dialog.findChild<QRadioButton *>(
            QStringLiteral("taskPriorityUrgent"));
        auto *due = dialog.findChild<QDateEdit *>(
            QStringLiteral("taskDueDateEdit"));
        QVERIFY(title);
        QVERIFY(normal);
        QVERIFY(deadline);
        QVERIFY(urgent);
        QVERIFY(due);
        QVERIFY(normal->isChecked());
        QVERIFY(!due->isEnabled());
        QCOMPARE(dialog.dueDate(), QString());
        QCOMPARE(normal->text(), QStringLiteral("Обычное"));
        QCOMPARE(deadline->text(), QStringLiteral("К сроку"));
        QCOMPARE(urgent->text(), QStringLiteral("Срочно"));
        QVERIFY(!normal->text().contains(QStringLiteral("сер")));
        QVERIFY(!deadline->text().contains(QStringLiteral("жёлт")));
        QVERIFY(!urgent->text().contains(QStringLiteral("красн")));
        auto *priorityBox = dialog.findChild<QFrame *>(
            QStringLiteral("taskPriorityBox"));
        QVERIFY(priorityBox);
        QVERIFY(priorityBox->styleSheet().contains(QStringLiteral("#7A7A7A")));
        QVERIFY(priorityBox->styleSheet().contains(QStringLiteral("#D4A017")));
        QVERIFY(priorityBox->styleSheet().contains(QStringLiteral("#C62828")));
        auto *attach = dialog.findChild<QPushButton *>(
            QStringLiteral("taskAttachButton"));
        QVERIFY(attach);
        auto *attachHint = dialog.findChild<QLabel *>(
            QStringLiteral("taskAttachmentsHint"));
        QVERIFY(attachHint);
        QVERIFY(attachHint->text().contains(QStringLiteral("автоочист")));

        urgent->setChecked(true);
        QVERIFY(urgent->isChecked());
        QVERIFY(!due->isEnabled());
        QCOMPARE(dialog.dueDate(), QString());
        QCOMPARE(dialog.selectedPriority(), QStringLiteral("urgent"));

        deadline->setChecked(true);
        QVERIFY(deadline->isChecked());
        QVERIFY(due->isEnabled());
        QVERIFY(due->minimumDate() >= QDate::currentDate());
        QVERIFY(!dialog.dueDate().isEmpty());
        const QDate chosen = QDate::currentDate().addDays(5);
        due->setDate(chosen);
        QCOMPARE(dialog.dueDate(),
                 chosen.toString(QStringLiteral("yyyy-MM-dd")));

        urgent->setChecked(true);
        QVERIFY(!due->isEnabled());
        QCOMPARE(dialog.dueDate(), QString());
        QVERIFY(due->date() >= QDate::currentDate());

        QVERIFY(TaskDialog::validationError(
                    QString(), QStringLiteral("desc"),
                    QStringLiteral("normal"), QString(), QStringLiteral("u"))
                    .contains(QStringLiteral("заголовок")));
        QVERIFY(TaskDialog::validationError(
                    QStringLiteral("t"), QString(), QStringLiteral("deadline"),
                    QDate::currentDate().addDays(-1)
                        .toString(QStringLiteral("yyyy-MM-dd")),
                    QStringLiteral("u"))
                    .contains(QStringLiteral("прошлом")));
        QVERIFY(TaskDialog::validationError(
                    QStringLiteral("t"), QString(), QStringLiteral("deadline"),
                    QDate::currentDate().addDays(2)
                        .toString(QStringLiteral("yyyy-MM-dd")),
                    QStringLiteral("u"))
                    .isEmpty());
    }

    void taskDialogSubmitsCreateRequest()
    {
        TaskDialog dialog(m_api, QStringLiteral("chat-1"),
                          QStringLiteral("msg-1"), QStringLiteral("user-2"),
                          QStringLiteral("Иван Петров"), nullptr);
        auto *title = dialog.findChild<QLineEdit *>(
            QStringLiteral("taskTitleEdit"));
        auto *description = dialog.findChild<QPlainTextEdit *>(
            QStringLiteral("taskDescriptionEdit"));
        auto *deadline = dialog.findChild<QRadioButton *>(
            QStringLiteral("taskPriorityDeadline"));
        auto *due = dialog.findChild<QDateEdit *>(
            QStringLiteral("taskDueDateEdit"));
        auto *issue = dialog.findChild<QPushButton *>(
            QStringLiteral("taskIssueButton"));
        QVERIFY(title);
        QVERIFY(description);
        QVERIFY(deadline);
        QVERIFY(due);
        QVERIFY(issue);

        title->setText(QStringLiteral("Сдать отчёт"));
        description->setPlainText(QStringLiteral("До конца недели"));
        deadline->setChecked(true);
        const QDate chosen = QDate::currentDate().addDays(3);
        due->setDate(chosen);

        QSignalSpy created(m_api, &ApiClient::taskCreated);
        issue->click();
        QTRY_COMPARE_WITH_TIMEOUT(created.count(), 1, 5000);
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QCOMPARE(created.at(0).at(0).toString().isEmpty(), false);

        const QJsonObject body =
            QJsonDocument::fromJson(m_server.lastCreateBody).object();
        QCOMPARE(body.value(QStringLiteral("chat_id")).toString(),
                 QStringLiteral("chat-1"));
        QCOMPARE(body.value(QStringLiteral("source_message_id")).toString(),
                 QStringLiteral("msg-1"));
        QCOMPARE(body.value(QStringLiteral("assignee_id")).toString(),
                 QStringLiteral("user-2"));
        QCOMPARE(body.value(QStringLiteral("title")).toString(),
                 QStringLiteral("Сдать отчёт"));
        QCOMPARE(body.value(QStringLiteral("description")).toString(),
                 QStringLiteral("До конца недели"));
        QCOMPARE(body.value(QStringLiteral("priority")).toString(),
                 QStringLiteral("deadline"));
        QCOMPARE(body.value(QStringLiteral("due_date")).toString(),
                 chosen.toString(QStringLiteral("yyyy-MM-dd")));
        QVERIFY(!m_server.lastCreateIdempotency.isEmpty());
        QVERIFY(!m_server.lastCreateBody.contains("password"));
        QVERIFY(!m_server.lastCreateBody.contains("attachment_ids"));
    }

    void taskDialogUploadsAttachmentAndSubmitsIds()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath(QStringLiteral("task.txt"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("taskbody");
        file.close();

        TaskDialog dialog(m_api, QStringLiteral("chat-1"),
                          QStringLiteral("msg-1"), QStringLiteral("user-2"),
                          QStringLiteral("Иван Петров"), nullptr);
        dialog.attachFiles(QStringList{path});
        QTRY_COMPARE_WITH_TIMEOUT(dialog.attachmentCount(), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(dialog.attachmentIds().size(), 1, 5000);
        QCOMPARE(dialog.attachmentIds().first(),
                 QStringLiteral("att-task-1"));
        auto *attachHint = dialog.findChild<QLabel *>(
            QStringLiteral("taskAttachmentsHint"));
        QVERIFY(attachHint);
        QVERIFY(attachHint->text().contains(QStringLiteral("не защищены")));

        auto *title = dialog.findChild<QLineEdit *>(
            QStringLiteral("taskTitleEdit"));
        auto *issue = dialog.findChild<QPushButton *>(
            QStringLiteral("taskIssueButton"));
        QVERIFY(title);
        QVERIFY(issue);
        title->setText(QStringLiteral("Задание с файлом"));
        QSignalSpy created(m_api, &ApiClient::taskCreated);
        QTRY_VERIFY_WITH_TIMEOUT(issue->isEnabled(), 5000);
        issue->click();
        QTRY_COMPARE_WITH_TIMEOUT(created.count(), 1, 5000);
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        const QJsonObject body =
            QJsonDocument::fromJson(m_server.lastCreateBody).object();
        const QJsonArray ids =
            body.value(QStringLiteral("attachment_ids")).toArray();
        QCOMPARE(ids.size(), 1);
        QCOMPARE(ids.first().toString(), QStringLiteral("att-task-1"));
    }

    void taskApiListCreateStatusCancelReopen()
    {
        QSignalSpy listed(m_api, &ApiClient::tasksReceived);
        m_api->listTasks(QStringLiteral("creator"), QStringLiteral("new"),
                         QStringLiteral("deadline"), true);
        QTRY_COMPARE_WITH_TIMEOUT(listed.count(), 1, 5000);
        QCOMPARE(listed.at(0).at(0).toString(), QStringLiteral("creator"));
        const QVector<Task> tasks =
            qvariant_cast<QVector<Task>>(listed.at(0).at(1));
        QCOMPARE(tasks.size(), 1);
        QCOMPARE(tasks.first().id, QStringLiteral("task-1"));
        QVERIFY(m_server.lastTaskQuery.contains("role=creator"));
        QVERIFY(m_server.lastTaskQuery.contains("status=new"));
        QVERIFY(m_server.lastTaskQuery.contains("priority=deadline"));
        QVERIFY(m_server.lastTaskQuery.contains("overdue=true"));

        QSignalSpy created(m_api, &ApiClient::taskCreated);
        m_api->createTask(QStringLiteral("chat-1"),
                          QStringLiteral("msg-1"),
                          QStringLiteral("user-2"),
                          QStringLiteral("Проверить отчёт"),
                          QStringLiteral("Описание"),
                          QStringLiteral("deadline"),
                          QDate::currentDate().addDays(7)
                              .toString(QStringLiteral("yyyy-MM-dd")),
                          QStringLiteral("req-42"));
        QTRY_COMPARE_WITH_TIMEOUT(created.count(), 1, 5000);
        QCOMPARE(created.at(0).at(0).toString(), QStringLiteral("req-42"));
        QCOMPARE(m_server.lastCreateIdempotency,
                 QByteArrayLiteral("req-42"));

        QSignalSpy urgentCreated(m_api, &ApiClient::taskCreated);
        m_api->createTask(QStringLiteral("chat-1"), QString(),
                          QStringLiteral("user-2"),
                          QStringLiteral("Срочно без даты"), QString(),
                          QStringLiteral("urgent"), QString(),
                          QStringLiteral("req-urgent"));
        QTRY_COMPARE_WITH_TIMEOUT(urgentCreated.count(), 1, 5000);
        const QJsonObject urgentBody =
            QJsonDocument::fromJson(m_server.lastCreateBody).object();
        QCOMPARE(urgentBody.value(QStringLiteral("priority")).toString(),
                 QStringLiteral("urgent"));
        QVERIFY(!urgentBody.contains(QStringLiteral("due_date")));
        QVERIFY(!urgentBody.contains(QStringLiteral("source_message_id")));

        QSignalSpy statusChanged(m_api, &ApiClient::taskStatusChanged);
        m_api->changeTaskStatus(QStringLiteral("task-1"),
                                QStringLiteral("in_progress"));
        QTRY_COMPARE_WITH_TIMEOUT(statusChanged.count(), 1, 5000);
        QCOMPARE(statusChanged.at(0).at(0).value<Task>().status,
                 QStringLiteral("in_progress"));
        QCOMPARE(QJsonDocument::fromJson(m_server.lastStatusBody)
                     .object()
                     .value(QStringLiteral("status"))
                     .toString(),
                 QStringLiteral("in_progress"));

        QSignalSpy cancelled(m_api, &ApiClient::taskCancelled);
        m_api->cancelTask(QStringLiteral("task-1"),
                          QStringLiteral("передумали"));
        QTRY_COMPARE_WITH_TIMEOUT(cancelled.count(), 1, 5000);
        QCOMPARE(cancelled.at(0).at(0).value<Task>().status,
                 QStringLiteral("cancelled"));
        QCOMPARE(QJsonDocument::fromJson(m_server.lastCancelBody)
                     .object()
                     .value(QStringLiteral("reason"))
                     .toString(),
                 QStringLiteral("передумали"));

        QSignalSpy reopened(m_api, &ApiClient::taskReopened);
        m_api->reopenTask(QStringLiteral("task-1"),
                          QStringLiteral("нужно доработать"));
        QTRY_COMPARE_WITH_TIMEOUT(reopened.count(), 1, 5000);
        QCOMPARE(reopened.at(0).at(0).value<Task>().status,
                 QStringLiteral("in_progress"));

        QSignalSpy updated(m_api, &ApiClient::taskUpdated);
        m_api->updateTask(QStringLiteral("task-1"),
                          QJsonObject{{QStringLiteral("title"),
                                       QStringLiteral("Новый заголовок")}});
        QTRY_COMPARE_WITH_TIMEOUT(updated.count(), 1, 5000);
        QCOMPARE(QJsonDocument::fromJson(m_server.lastPatchBody)
                     .object()
                     .value(QStringLiteral("title"))
                     .toString(),
                 QStringLiteral("Новый заголовок"));
    }

    void tasksPageLoadsAndOpensTask()
    {
        TasksPage page(m_api);
        QSignalSpy badge(&page, &TasksPage::activeTaskCountChanged);
        QJsonObject user{
            {QStringLiteral("id"), QStringLiteral("user-2")},
            {QStringLiteral("full_name"), QStringLiteral("Иван Петров")},
            {QStringLiteral("role"), QStringLiteral("manager")},
        };
        page.start(user);
        QVERIFY(page.isActive());
        QTRY_VERIFY_WITH_TIMEOUT(badge.count() >= 1, 5000);
        QCOMPARE(badge.last().at(0).toInt(), 1);
        page.openTask(Task::fromJson(taskJson()));
        page.refresh();
        page.stop();
        QVERIFY(!page.isActive());
    }

    void rdpLaunchCommands()
    {
        QCOMPARE(RdpController::formatEndpoint(QStringLiteral("192.168.1.5"),
                                               3389),
                 QStringLiteral("192.168.1.5:3389"));
        QCOMPARE(RdpController::formatEndpoint(QStringLiteral("fe80::1"),
                                               3390),
                 QStringLiteral("[fe80::1]:3390"));

        const RdpController::Launch windows = RdpController::buildLaunch(
            RdpController::Platform::Windows,
            RdpController::Client::WindowsMstsc,
            QStringLiteral("192.168.1.5"), 3389);
        QVERIFY(windows.isValid());
        QCOMPARE(windows.program, QStringLiteral("mstsc"));
        QCOMPARE(windows.arguments,
                 QStringList{QStringLiteral("/v:192.168.1.5:3389")});
        QVERIFY(!windows.arguments.join(QLatin1Char(' ')).contains(
            QStringLiteral("password")));
        QVERIFY(!windows.arguments.join(QLatin1Char(' ')).contains(
            QStringLiteral("/p:")));

        const RdpController::Launch xfreerdp = RdpController::buildLaunch(
            RdpController::Platform::Linux,
            RdpController::Client::LinuxXFreeRdp,
            QStringLiteral("192.168.1.5"), 3390);
        QVERIFY(xfreerdp.isValid());
        QCOMPARE(xfreerdp.program, QStringLiteral("xfreerdp"));
        QCOMPARE(xfreerdp.arguments,
                 QStringList{QStringLiteral("/v:192.168.1.5:3390")});
        QCOMPARE(RdpController::clientId(RdpController::Client::LinuxXFreeRdp),
                 QStringLiteral("linux_xfreerdp"));

        const RdpController::Launch remmina = RdpController::buildLaunch(
            RdpController::Platform::Linux,
            RdpController::Client::LinuxRemmina,
            QStringLiteral("192.168.1.5"), 3389);
        QVERIFY(remmina.isValid());
        QCOMPARE(remmina.program, QStringLiteral("remmina"));
        const QStringList remminaArguments{
            QStringLiteral("-c"), QStringLiteral("rdp://192.168.1.5:3389")};
        QCOMPARE(remmina.arguments, remminaArguments);
        QCOMPARE(RdpController::clientId(RdpController::Client::LinuxRemmina),
                 QStringLiteral("linux_remmina"));

        QCOMPARE(RdpController::chooseLinuxClient(true, true),
                 RdpController::Client::LinuxXFreeRdp);
        QCOMPARE(RdpController::chooseLinuxClient(false, true),
                 RdpController::Client::LinuxRemmina);
        QCOMPARE(RdpController::chooseLinuxClient(false, false),
                 RdpController::Client::None);
    }

    void rdpSupportAndAuditApi()
    {
        QSignalSpy support(m_api, &ApiClient::supportInfoReceived);
        m_api->getSupportInfo(QStringLiteral("user-2"));
        QTRY_COMPARE_WITH_TIMEOUT(support.count(), 1, 5000);
        QCOMPARE(support.at(0).at(0).toString(), QStringLiteral("user-2"));
        const QJsonObject info = support.at(0).at(1).value<QJsonObject>();
        QVERIFY(info.value(QStringLiteral("rdp_enabled")).toBool());
        QCOMPARE(info.value(QStringLiteral("rdp_host")).toString(),
                 QStringLiteral("192.168.1.50"));
        QCOMPARE(info.value(QStringLiteral("rdp_port")).toInt(), 3390);

        QSignalSpy audit(m_api, &ApiClient::rdpAuditRecorded);
        m_api->recordRdpAudit(QStringLiteral("user-2"),
                              QStringLiteral("192.168.1.50"), 3390,
                              QStringLiteral("linux_xfreerdp"));
        QTRY_COMPARE_WITH_TIMEOUT(audit.count(), 1, 5000);
        QCOMPARE(audit.at(0).at(0).toString(), QStringLiteral("user-2"));
        const QJsonObject auditBody =
            QJsonDocument::fromJson(m_server.lastAuditBody).object();
        QCOMPARE(auditBody.value(QStringLiteral("host")).toString(),
                 QStringLiteral("192.168.1.50"));
        QCOMPARE(auditBody.value(QStringLiteral("port")).toInt(), 3390);
        QCOMPARE(auditBody.value(QStringLiteral("client")).toString(),
                 QStringLiteral("linux_xfreerdp"));
        QVERIFY(!m_server.lastAuditBody.contains("password"));

        QSignalSpy disabledSupport(m_api, &ApiClient::supportInfoReceived);
        m_api->getSupportInfo(QStringLiteral("user-3"));
        QTRY_COMPARE_WITH_TIMEOUT(disabledSupport.count(), 1, 5000);
        const QJsonObject disabledInfo =
            disabledSupport.at(0).at(1).value<QJsonObject>();
        QVERIFY(!disabledInfo.value(QStringLiteral("rdp_enabled")).toBool());
        QVERIFY(!disabledInfo.value(QStringLiteral("available")).toBool());

        QSignalSpy failed(m_api, &ApiClient::requestFailedDetailed);
        m_api->recordRdpAudit(QStringLiteral("user-3"),
                              QStringLiteral("192.168.1.60"), 3389,
                              QStringLiteral("linux_xfreerdp"));
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
        QCOMPARE(failed.at(0).at(2).toString(),
                 QStringLiteral("RDP_DISABLED"));
    }

private:
    TasksMockServer m_server;
    ApiClient *m_api = nullptr;
};

QTEST_MAIN(TasksTest)

#include "tst_tasks.moc"
