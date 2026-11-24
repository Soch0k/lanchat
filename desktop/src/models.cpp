#include "models.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QLocale>
#include <QUuid>

namespace {

bool isUuidText(const QString &text)
{
    return !text.trimmed().isEmpty() && !QUuid(text.trimmed()).isNull();
}

qint64 int64Value(const QJsonValue &value)
{
    return static_cast<qint64>(value.toDouble());
}

QString stringValue(const QJsonValue &value)
{
    return value.isString() ? value.toString() : QString();
}

QString normalizedKind(const QString &kind, const QString &mime)
{
    if (!kind.isEmpty()) {
        return kind;
    }
    if (mime.startsWith(QStringLiteral("image/"))) {
        return QStringLiteral("image");
    }
    if (mime.startsWith(QStringLiteral("video/"))) {
        return QStringLiteral("video");
    }
    if (mime.startsWith(QStringLiteral("audio/"))) {
        return QStringLiteral("audio");
    }
    return QStringLiteral("file");
}

} // namespace

QString formatByteSize(qint64 bytes)
{
    if (bytes < 0) {
        return QStringLiteral("—");
    }
    if (bytes < 1024) {
        return QStringLiteral("%1 Б").arg(bytes);
    }

    static const QString units[] = {
        QStringLiteral("КБ"), QStringLiteral("МБ"),
        QStringLiteral("ГБ"), QStringLiteral("ТБ")};
    double value = static_cast<double>(bytes);
    int unit = -1;
    do {
        value /= 1024.0;
        ++unit;
    } while (value >= 1024.0 && unit < 3);

    const int precision = value >= 100.0 ? 0 : (value >= 10.0 ? 1 : 2);
    const QString number = QLocale(QLocale::Russian).toString(value, 'f',
                                                              precision);
    // Единицы — QStringLiteral с кириллицей: fromLatin1() здесь раньше
    // превращал «ГБ» в «Ð“Ð‘»/квадраты — это было видно в админ-панели.
    return QStringLiteral("%1 %2").arg(number, units[unit]);
}

qint64 parseIsoTimestamp(const QString &text)
{
    if (text.trimmed().isEmpty()) {
        return 0;
    }

    QDateTime dateTime = QDateTime::fromString(text, Qt::ISODateWithMs);
    if (!dateTime.isValid()) {
        dateTime = QDateTime::fromString(text, Qt::ISODate);
    }
    if (!dateTime.isValid()) {
        return 0;
    }
    return dateTime.toMSecsSinceEpoch();
}

bool Attachment::isImage() const
{
    return kind == QStringLiteral("image")
        || (mime.startsWith(QStringLiteral("image/"))
            && !mime.contains(QStringLiteral("svg"), Qt::CaseInsensitive));
}

QString Attachment::displayName() const
{
    const QString trimmed = filename.trimmed();
    return trimmed.isEmpty() ? QStringLiteral("Файл") : trimmed;
}

Attachment Attachment::fromJson(const QJsonObject &object)
{
    Attachment attachment;
    attachment.id = stringValue(object.value(QStringLiteral("id")));
    attachment.messageId =
        stringValue(object.value(QStringLiteral("message_id")));
    attachment.filename = stringValue(object.value(QStringLiteral("filename")));
    attachment.mime = stringValue(object.value(QStringLiteral("mime")));
    attachment.size = int64Value(object.value(QStringLiteral("size")));
    attachment.sha256 = stringValue(object.value(QStringLiteral("sha256")));
    attachment.kind = normalizedKind(
        stringValue(object.value(QStringLiteral("kind"))), attachment.mime);
    attachment.width = object.value(QStringLiteral("width")).toInt();
    attachment.height = object.value(QStringLiteral("height")).toInt();
    attachment.thumbnailAvailable =
        object.value(QStringLiteral("thumbnail_available")).toBool();
    attachment.uploadedBy =
        stringValue(object.value(QStringLiteral("uploaded_by")));
    attachment.linkedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("linked_at"))));
    attachment.createdAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("created_at"))));
    attachment.deletedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("deleted_at"))));
    attachment.deletedReason =
        stringValue(object.value(QStringLiteral("deleted_reason")));
    attachment.protectedFlag =
        object.value(QStringLiteral("protected")).toBool();
    attachment.savedReference =
        object.value(QStringLiteral("saved_reference")).toBool();
    return attachment;
}

QJsonObject Attachment::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("message_id"), messageId);
    object.insert(QStringLiteral("filename"), filename);
    object.insert(QStringLiteral("mime"), mime);
    object.insert(QStringLiteral("size"), static_cast<double>(size));
    object.insert(QStringLiteral("sha256"), sha256);
    object.insert(QStringLiteral("kind"), kind);
    if (width > 0) {
        object.insert(QStringLiteral("width"), width);
    }
    if (height > 0) {
        object.insert(QStringLiteral("height"), height);
    }
    object.insert(QStringLiteral("thumbnail_available"), thumbnailAvailable);
    object.insert(QStringLiteral("uploaded_by"), uploadedBy);
    object.insert(QStringLiteral("created_at_ms"),
                  static_cast<double>(createdAtMs));
    object.insert(QStringLiteral("linked_at_ms"),
                  static_cast<double>(linkedAtMs));
    object.insert(QStringLiteral("deleted_at_ms"),
                  static_cast<double>(deletedAtMs));
    object.insert(QStringLiteral("deleted_reason"), deletedReason);
    object.insert(QStringLiteral("protected"), protectedFlag);
    object.insert(QStringLiteral("saved_reference"), savedReference);
    return object;
}

TaskEvent TaskEvent::fromJson(const QJsonObject &object)
{
    TaskEvent event;
    event.id = stringValue(object.value(QStringLiteral("id")));
    event.taskId = stringValue(object.value(QStringLiteral("task_id")));
    event.actorId = stringValue(object.value(QStringLiteral("actor_id")));
    event.type = stringValue(object.value(QStringLiteral("type")));
    event.payload = object.value(QStringLiteral("payload")).toObject();
    event.createdAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("created_at"))));
    if (event.createdAtMs == 0) {
        event.createdAtMs = int64Value(
            object.value(QStringLiteral("created_at_ms")));
    }
    return event;
}

QJsonObject TaskEvent::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("task_id"), taskId);
    object.insert(QStringLiteral("actor_id"), actorId);
    object.insert(QStringLiteral("type"), type);
    object.insert(QStringLiteral("payload"), payload);
    object.insert(QStringLiteral("created_at_ms"),
                  static_cast<double>(createdAtMs));
    return object;
}

Task Task::fromJson(const QJsonObject &object)
{
    Task task;
    task.id = stringValue(object.value(QStringLiteral("id")));
    task.chatId = stringValue(object.value(QStringLiteral("chat_id")));
    task.sourceMessageId =
        stringValue(object.value(QStringLiteral("source_message_id")));
    task.creatorId = stringValue(object.value(QStringLiteral("creator_id")));
    task.assigneeId = stringValue(object.value(QStringLiteral("assignee_id")));
    task.title = stringValue(object.value(QStringLiteral("title")));
    task.description =
        stringValue(object.value(QStringLiteral("description")));
    task.priority = stringValue(object.value(QStringLiteral("priority")));
    if (task.priority.isEmpty()) {
        task.priority = QStringLiteral("normal");
    }
    task.dueDate = stringValue(object.value(QStringLiteral("due_date")));
    task.status = stringValue(object.value(QStringLiteral("status")));
    if (task.status.isEmpty()) {
        task.status = QStringLiteral("new");
    }
    task.createdAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("created_at"))));
    if (task.createdAtMs == 0) {
        task.createdAtMs = int64Value(
            object.value(QStringLiteral("created_at_ms")));
    }
    task.updatedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("updated_at"))));
    if (task.updatedAtMs == 0) {
        task.updatedAtMs = int64Value(
            object.value(QStringLiteral("updated_at_ms")));
    }
    task.completedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("completed_at"))));
    if (task.completedAtMs == 0) {
        task.completedAtMs = int64Value(
            object.value(QStringLiteral("completed_at_ms")));
    }
    task.cancelledAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("cancelled_at"))));
    if (task.cancelledAtMs == 0) {
        task.cancelledAtMs = int64Value(
            object.value(QStringLiteral("cancelled_at_ms")));
    }
    task.overdue = object.value(QStringLiteral("overdue")).toBool();
    task.taskCardMessageId =
        stringValue(object.value(QStringLiteral("task_card_message_id")));
    task.lastEventSeq = int64Value(
        object.value(QStringLiteral("last_event_seq")));

    const QJsonValue attachments =
        object.value(QStringLiteral("attachments"));
    if (attachments.isArray()) {
        const QJsonArray array = attachments.toArray();
        task.attachments.reserve(array.size());
        for (const QJsonValue &value : array) {
            if (!value.isObject()) {
                continue;
            }
            const Attachment attachment =
                Attachment::fromJson(value.toObject());
            if (attachment.isValid()) {
                task.attachments.append(attachment);
            }
        }
    }

    const QJsonValue events = object.value(QStringLiteral("events"));
    if (events.isArray()) {
        const QJsonArray array = events.toArray();
        task.events.reserve(array.size());
        for (const QJsonValue &value : array) {
            if (value.isObject()) {
                const TaskEvent event = TaskEvent::fromJson(value.toObject());
                if (event.isValid()) {
                    task.events.append(event);
                }
            }
        }
    }
    return task;
}

QJsonObject Task::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("chat_id"), chatId);
    object.insert(QStringLiteral("source_message_id"), sourceMessageId);
    object.insert(QStringLiteral("creator_id"), creatorId);
    object.insert(QStringLiteral("assignee_id"), assigneeId);
    object.insert(QStringLiteral("title"), title);
    object.insert(QStringLiteral("description"), description);
    object.insert(QStringLiteral("priority"), priority);
    object.insert(QStringLiteral("due_date"), dueDate);
    object.insert(QStringLiteral("status"), status);
    object.insert(QStringLiteral("created_at_ms"),
                  static_cast<double>(createdAtMs));
    object.insert(QStringLiteral("updated_at_ms"),
                  static_cast<double>(updatedAtMs));
    object.insert(QStringLiteral("completed_at_ms"),
                  static_cast<double>(completedAtMs));
    object.insert(QStringLiteral("cancelled_at_ms"),
                  static_cast<double>(cancelledAtMs));
    object.insert(QStringLiteral("overdue"), overdue);
    object.insert(QStringLiteral("task_card_message_id"), taskCardMessageId);
    object.insert(QStringLiteral("last_event_seq"),
                  static_cast<double>(lastEventSeq));
    QJsonArray attachmentArray;
    for (const Attachment &attachment : attachments) {
        attachmentArray.append(attachment.toJson());
    }
    object.insert(QStringLiteral("attachments"), attachmentArray);
    QJsonArray eventArray;
    for (const TaskEvent &event : events) {
        eventArray.append(event.toJson());
    }
    object.insert(QStringLiteral("events"), eventArray);
    return object;
}

QString UserSummary::displayName() const
{
    const QString trimmedName = fullName.trimmed();
    if (!trimmedName.isEmpty()) {
        return trimmedName;
    }
    const QString trimmedUsername = username.trimmed();
    if (!trimmedUsername.isEmpty()) {
        return trimmedUsername;
    }
    return QStringLiteral("Пользователь");
}

UserSummary UserSummary::fromJson(const QJsonObject &object)
{
    UserSummary user;
    user.id = stringValue(object.value(QStringLiteral("id")));
    user.username = stringValue(object.value(QStringLiteral("username")));
    user.fullName = stringValue(object.value(QStringLiteral("full_name")));
    user.position = stringValue(object.value(QStringLiteral("position")));
    user.role = stringValue(object.value(QStringLiteral("role")));
    user.status = stringValue(object.value(QStringLiteral("status")));
    return user;
}

QJsonObject UserSummary::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("username"), username);
    object.insert(QStringLiteral("full_name"), fullName);
    object.insert(QStringLiteral("position"), position);
    object.insert(QStringLiteral("role"), role);
    object.insert(QStringLiteral("status"), status);
    return object;
}

QString AdminUser::displayName() const
{
    if (!fullName.trimmed().isEmpty()) {
        return fullName.trimmed();
    }
    if (!username.trimmed().isEmpty()) {
        return username.trimmed();
    }
    return QStringLiteral("Пользователь");
}

QString AdminUser::initials() const
{
    const QStringList parts = displayName().split(QLatin1Char(' '),
                                                  Qt::SkipEmptyParts);
    QString result;
    for (const QString &part : parts.mid(0, 2)) {
        if (!part.isEmpty()) {
            result += part.at(0).toUpper();
        }
    }
    return result;
}

AdminUser AdminUser::fromJson(const QJsonObject &object)
{
    AdminUser user;
    user.id = stringValue(object.value(QStringLiteral("id")));
    user.username = stringValue(object.value(QStringLiteral("username")));
    user.fullName = stringValue(object.value(QStringLiteral("full_name")));
    user.position = stringValue(object.value(QStringLiteral("position")));
    user.role = stringValue(object.value(QStringLiteral("role")));
    user.status = stringValue(object.value(QStringLiteral("status")));
    user.managerId = stringValue(object.value(QStringLiteral("manager_id")));
    user.email = stringValue(object.value(QStringLiteral("email")));
    user.phone = stringValue(object.value(QStringLiteral("phone")));
    user.rdpHost = stringValue(object.value(QStringLiteral("rdp_host")));
    user.rdpPort = object.value(QStringLiteral("rdp_port")).toInt(3389);
    if (user.rdpPort < 1 || user.rdpPort > 65535) {
        user.rdpPort = 3389;
    }
    user.rdpEnabled =
        object.value(QStringLiteral("rdp_enabled")).toBool();
    user.hostname = stringValue(object.value(QStringLiteral("hostname")));
    user.lastIp = stringValue(object.value(QStringLiteral("last_ip")));
    user.createdAtMs =
        parseIsoTimestamp(stringValue(object.value(QStringLiteral("created_at"))));
    user.updatedAtMs =
        parseIsoTimestamp(stringValue(object.value(QStringLiteral("updated_at"))));
    user.lastSeenAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("last_seen_at"))));

    const QJsonValue workplace = object.value(QStringLiteral("workplace"));
    if (workplace.isObject()) {
        const QJsonObject workplaceObject = workplace.toObject();
        user.workplaceId = stringValue(
            workplaceObject.value(QStringLiteral("id")));
        user.workplaceName = stringValue(
            workplaceObject.value(QStringLiteral("name")));
    } else if (workplace.isString()) {
        // Текущий сервер отдаёт workplace строкой, OpenAPI — объектом.
        user.workplaceName = workplace.toString();
    }
    if (user.workplaceId.isEmpty()) {
        user.workplaceId = stringValue(
            object.value(QStringLiteral("workplace_id")));
    }
    if (user.workplaceName.isEmpty()) {
        user.workplaceName = stringValue(
            object.value(QStringLiteral("workplace_name")));
    }

    const QJsonValue department = object.value(QStringLiteral("department"));
    if (department.isObject()) {
        const QJsonObject departmentObject = department.toObject();
        user.departmentId = stringValue(
            departmentObject.value(QStringLiteral("id")));
        user.departmentName = stringValue(
            departmentObject.value(QStringLiteral("name")));
    } else if (department.isString()) {
        user.departmentName = department.toString();
    }
    if (user.departmentId.isEmpty()) {
        user.departmentId = stringValue(
            object.value(QStringLiteral("department_id")));
    }
    if (user.departmentName.isEmpty()) {
        user.departmentName = stringValue(
            object.value(QStringLiteral("department_name")));
    }
    return user;
}

QJsonObject AdminUser::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("username"), username);
    object.insert(QStringLiteral("full_name"), fullName);
    object.insert(QStringLiteral("position"), position);
    object.insert(QStringLiteral("role"), role);
    object.insert(QStringLiteral("status"), status);
    object.insert(QStringLiteral("workplace"), workplaceName);
    object.insert(QStringLiteral("department"), departmentName);
    object.insert(QStringLiteral("workplace_id"), workplaceId);
    object.insert(QStringLiteral("department_id"), departmentId);
    object.insert(QStringLiteral("manager_id"), managerId);
    object.insert(QStringLiteral("email"), email);
    object.insert(QStringLiteral("phone"), phone);
    object.insert(QStringLiteral("rdp_host"), rdpHost);
    object.insert(QStringLiteral("rdp_port"), rdpPort);
    object.insert(QStringLiteral("rdp_enabled"), rdpEnabled);
    object.insert(QStringLiteral("hostname"), hostname);
    object.insert(QStringLiteral("last_ip"), lastIp);
    object.insert(QStringLiteral("created_at_ms"),
                  static_cast<double>(createdAtMs));
    object.insert(QStringLiteral("updated_at_ms"),
                  static_cast<double>(updatedAtMs));
    object.insert(QStringLiteral("last_seen_at_ms"),
                  static_cast<double>(lastSeenAtMs));
    return object;
}

QJsonObject AdminUserDraft::toCreateJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("username"), username.trimmed());
    object.insert(QStringLiteral("full_name"), fullName.trimmed());
    object.insert(QStringLiteral("role"), role);
    if (!position.trimmed().isEmpty()) {
        object.insert(QStringLiteral("position"), position.trimmed());
    }
    if (!workplace.trimmed().isEmpty()) {
        object.insert(QStringLiteral("workplace"), workplace.trimmed());
        if (isUuidText(workplace)) {
            object.insert(QStringLiteral("workplace_id"),
                          workplace.trimmed());
        }
    }
    if (!department.trimmed().isEmpty()) {
        object.insert(QStringLiteral("department"), department.trimmed());
        if (isUuidText(department)) {
            object.insert(QStringLiteral("department_id"),
                          department.trimmed());
        }
    }
    if (!managerId.trimmed().isEmpty()) {
        object.insert(QStringLiteral("manager_id"), managerId.trimmed());
    }
    // email/phone есть в User и в текущем сервере; OpenAPI-черновик их
    // в AdminUserCreateRequest ещё не описывает.
    if (!email.trimmed().isEmpty()) {
        object.insert(QStringLiteral("email"), email.trimmed());
    }
    if (!phone.trimmed().isEmpty()) {
        object.insert(QStringLiteral("phone"), phone.trimmed());
    }
    return object;
}

QJsonObject AdminUserDraft::toPatch(const AdminUser &current) const
{
    QJsonObject patch;
    if (fullName.trimmed() != current.fullName
        && !fullName.trimmed().isEmpty()) {
        patch.insert(QStringLiteral("full_name"), fullName.trimmed());
    }
    if (position.trimmed() != current.position) {
        // Текущий сервер очищает поле пустой строкой; null он трактует как
        // «поле не передано».
        patch.insert(QStringLiteral("position"), position.trimmed());
    }
    if (role != current.role && !role.isEmpty()) {
        patch.insert(QStringLiteral("role"), role);
    }
    const QString currentWorkplace = !current.workplaceName.isEmpty()
        ? current.workplaceName
        : current.workplaceId;
    if (workplace.trimmed() != currentWorkplace) {
        patch.insert(QStringLiteral("workplace"), workplace.trimmed());
        // Для черновика OpenAPI: id очищается null, иначе — UUID.
        if (workplace.trimmed().isEmpty() || isUuidText(workplace)) {
            patch.insert(QStringLiteral("workplace_id"),
                         workplace.trimmed().isEmpty()
                             ? QJsonValue(QJsonValue::Null)
                             : QJsonValue(workplace.trimmed()));
        }
    }
    const QString currentDepartment = !current.departmentName.isEmpty()
        ? current.departmentName
        : current.departmentId;
    if (department.trimmed() != currentDepartment) {
        patch.insert(QStringLiteral("department"), department.trimmed());
        if (department.trimmed().isEmpty() || isUuidText(department)) {
            patch.insert(QStringLiteral("department_id"),
                         department.trimmed().isEmpty()
                             ? QJsonValue(QJsonValue::Null)
                             : QJsonValue(department.trimmed()));
        }
    }
    if (managerId.trimmed() != current.managerId) {
        patch.insert(QStringLiteral("manager_id"), managerId.trimmed());
    }
    // Расширение контракта, см. toCreateJson().
    if (email.trimmed() != current.email) {
        patch.insert(QStringLiteral("email"), email.trimmed());
    }
    if (phone.trimmed() != current.phone) {
        patch.insert(QStringLiteral("phone"), phone.trimmed());
    }
    return patch;
}

StorageSettings StorageSettings::fromJson(const QJsonObject &object)
{
    StorageSettings settings;
    settings.quotaBytes =
        int64Value(object.value(QStringLiteral("quota_bytes")));
    settings.dailyExtraQuotaBytes =
        int64Value(object.value(QStringLiteral("daily_extra_quota_bytes")));
    settings.quotaEffectiveToday =
        int64Value(object.value(QStringLiteral("quota_effective_today")));
    settings.cleanupBytes =
        int64Value(object.value(QStringLiteral("cleanup_bytes")));
    settings.timezone =
        stringValue(object.value(QStringLiteral("timezone")));
    settings.diskPressureCleanup =
        object.value(QStringLiteral("disk_pressure_cleanup")).toBool(true);
    settings.protectActiveTasks =
        object.value(QStringLiteral("protect_active_tasks")).toBool(true);
    settings.taskGraceDays =
        object.value(QStringLiteral("task_grace_days")).toInt();
    settings.taskProtectionMaxDays =
        object.value(QStringLiteral("task_protection_max_days")).toInt(30);
    settings.maxFileBytes =
        int64Value(object.value(QStringLiteral("max_file_bytes")));
    settings.maxReservedBytesPerUser =
        int64Value(object.value(QStringLiteral("max_reserved_bytes_per_user")));
    settings.uploadSessionTtlSeconds =
        object.value(QStringLiteral("upload_session_ttl_seconds")).toInt(86400);
    settings.diskReserveMode =
        stringValue(object.value(QStringLiteral("disk_reserve_mode")));
    if (settings.diskReserveMode.isEmpty()) {
        settings.diskReserveMode = QStringLiteral("auto");
    }
    settings.diskReserveBytes =
        int64Value(object.value(QStringLiteral("disk_reserve_bytes")));
    const QJsonArray extensions =
        object.value(QStringLiteral("blocked_extensions")).toArray();
    for (const QJsonValue &value : extensions) {
        if (value.isString()) {
            settings.blockedExtensions.append(value.toString());
        }
    }
    settings.clamavEnabled =
        object.value(QStringLiteral("clamav_enabled")).toBool();
    settings.volumeBytes =
        int64Value(object.value(QStringLiteral("volume_bytes")));
    settings.qPlusEVolumeRatio =
        object.value(QStringLiteral("q_plus_e_volume_ratio")).toDouble();
    settings.uploadsBlocked =
        object.value(QStringLiteral("uploads_blocked")).toBool();
    const QJsonArray warnings =
        object.value(QStringLiteral("warnings")).toArray();
    for (const QJsonValue &value : warnings) {
        if (value.isString()) {
            settings.warnings.append(value.toString());
        }
    }
    settings.updatedAtMs =
        parseIsoTimestamp(stringValue(object.value(QStringLiteral("updated_at"))));
    return settings;
}

QJsonObject StorageSettings::toUpdateJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("quota_bytes"),
                  static_cast<double>(quotaBytes));
    object.insert(QStringLiteral("daily_extra_quota_bytes"),
                  static_cast<double>(dailyExtraQuotaBytes));
    object.insert(QStringLiteral("cleanup_bytes"),
                  static_cast<double>(cleanupBytes));
    if (!timezone.isEmpty()) {
        object.insert(QStringLiteral("timezone"), timezone);
    }
    object.insert(QStringLiteral("disk_pressure_cleanup"),
                  diskPressureCleanup);
    object.insert(QStringLiteral("protect_active_tasks"), protectActiveTasks);
    object.insert(QStringLiteral("task_grace_days"), taskGraceDays);
    object.insert(QStringLiteral("task_protection_max_days"),
                  taskProtectionMaxDays);
    if (maxFileBytes > 0) {
        object.insert(QStringLiteral("max_file_bytes"),
                      static_cast<double>(maxFileBytes));
    }
    if (maxReservedBytesPerUser > 0) {
        object.insert(QStringLiteral("max_reserved_bytes_per_user"),
                      static_cast<double>(maxReservedBytesPerUser));
    }
    object.insert(QStringLiteral("upload_session_ttl_seconds"),
                  uploadSessionTtlSeconds);
    object.insert(QStringLiteral("disk_reserve_mode"), diskReserveMode);
    if (diskReserveBytes > 0) {
        object.insert(QStringLiteral("disk_reserve_bytes"),
                      static_cast<double>(diskReserveBytes));
    }
    QJsonArray extensions;
    for (const QString &extension : blockedExtensions) {
        extensions.append(extension);
    }
    object.insert(QStringLiteral("blocked_extensions"), extensions);
    object.insert(QStringLiteral("clamav_enabled"), clamavEnabled);
    return object;
}

StorageUsage StorageUsage::fromJson(const QJsonObject &object)
{
    StorageUsage usage;
    usage.quotaBytes =
        int64Value(object.value(QStringLiteral("quota_bytes")));
    usage.dailyExtraQuotaBytes =
        int64Value(object.value(QStringLiteral("daily_extra_quota_bytes")));
    usage.quotaEffectiveToday =
        int64Value(object.value(QStringLiteral("quota_effective_today")));
    usage.cleanupBytes =
        int64Value(object.value(QStringLiteral("cleanup_bytes")));
    usage.usedBytes =
        int64Value(object.value(QStringLiteral("used_bytes")));
    usage.reservedBytes =
        int64Value(object.value(QStringLiteral("reserved_bytes")));
    usage.effectiveUsedBytes =
        int64Value(object.value(QStringLiteral("effective_used_bytes")));
    usage.protectedBytes =
        int64Value(object.value(QStringLiteral("protected_bytes")));
    usage.savedBytes =
        int64Value(object.value(QStringLiteral("saved_bytes")));
    usage.diskTotalBytes =
        int64Value(object.value(QStringLiteral("disk_total_bytes")));
    usage.diskFreeBytes =
        int64Value(object.value(QStringLiteral("disk_free_bytes")));
    usage.diskReserveBytes =
        int64Value(object.value(QStringLiteral("disk_reserve_bytes")));
    usage.volumeUsedRatio =
        object.value(QStringLiteral("volume_used_ratio")).toDouble();
    usage.qPlusEVolumeRatio =
        object.value(QStringLiteral("q_plus_e_volume_ratio")).toDouble();
    usage.uploadsBlocked =
        object.value(QStringLiteral("uploads_blocked")).toBool();
    usage.blockReason =
        stringValue(object.value(QStringLiteral("block_reason")));
    usage.protectedOverQuota =
        object.value(QStringLiteral("protected_over_quota")).toBool();
    usage.cleanupRunning =
        object.value(QStringLiteral("cleanup_running")).toBool();
    usage.lastCleanupAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("last_cleanup_at"))));
    usage.nextCleanupAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("next_cleanup_at"))));
    usage.checkedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("checked_at"))));
    return usage;
}

CleanupRun CleanupRun::fromJson(const QJsonObject &object)
{
    CleanupRun run;
    run.id = stringValue(object.value(QStringLiteral("id")));
    run.trigger = stringValue(object.value(QStringLiteral("trigger")));
    run.status = stringValue(object.value(QStringLiteral("status")));
    run.startedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("started_at"))));
    run.finishedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("finished_at"))));
    run.usageBeforeBytes =
        int64Value(object.value(QStringLiteral("usage_before_bytes")));
    run.usageAfterBytes =
        int64Value(object.value(QStringLiteral("usage_after_bytes")));
    run.freedBytes =
        int64Value(object.value(QStringLiteral("freed_bytes")));
    run.deletedBlobs =
        object.value(QStringLiteral("deleted_blobs")).toInt();
    run.deletedAttachments =
        object.value(QStringLiteral("deleted_attachments")).toInt();
    run.skippedProtectedBytes =
        int64Value(object.value(QStringLiteral("skipped_protected_bytes")));
    run.error = stringValue(object.value(QStringLiteral("error")));
    return run;
}

AuditEntry AuditEntry::fromJson(const QJsonObject &object)
{
    AuditEntry entry;
    entry.id = stringValue(object.value(QStringLiteral("id")));
    entry.tsMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("ts"))));
    if (entry.tsMs == 0) {
        // Текущий сервер использует created_at вместо ts.
        entry.tsMs = parseIsoTimestamp(
            stringValue(object.value(QStringLiteral("created_at"))));
    }
    entry.actorId = stringValue(object.value(QStringLiteral("actor_id")));
    entry.actorUsername =
        stringValue(object.value(QStringLiteral("actor_username")));
    entry.action = stringValue(object.value(QStringLiteral("action")));
    entry.targetType =
        stringValue(object.value(QStringLiteral("target_type")));
    entry.targetId = stringValue(object.value(QStringLiteral("target_id")));
    entry.ipAddress =
        stringValue(object.value(QStringLiteral("ip_address")));
    if (entry.ipAddress.isEmpty()) {
        entry.ipAddress = stringValue(object.value(QStringLiteral("ip")));
    }
    entry.requestId =
        stringValue(object.value(QStringLiteral("request_id")));
    entry.details =
        object.value(QStringLiteral("details")).toObject();
    return entry;
}

QString AdminSession::statusLabel() const
{
    if (isRevoked()) {
        return QStringLiteral("Отозвана");
    }
    if (current) {
        return QStringLiteral("Текущая");
    }
    return QStringLiteral("Активна");
}

AdminSession AdminSession::fromJson(const QJsonObject &object)
{
    AdminSession session;
    session.id = stringValue(object.value(QStringLiteral("id")));
    session.userId = stringValue(object.value(QStringLiteral("user_id")));
    session.deviceName =
        stringValue(object.value(QStringLiteral("device_name")));
    session.platform = stringValue(object.value(QStringLiteral("platform")));
    session.appVersion =
        stringValue(object.value(QStringLiteral("app_version")));
    session.ipAddress =
        stringValue(object.value(QStringLiteral("ip_address")));
    session.hostname = stringValue(object.value(QStringLiteral("hostname")));
    session.createdAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("created_at"))));
    session.lastSeenAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("last_seen_at"))));
    session.expiresAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("expires_at"))));
    session.revokedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("revoked_at"))));
    session.revokedReason =
        stringValue(object.value(QStringLiteral("revoked_reason")));
    session.current = object.value(QStringLiteral("current")).toBool();
    return session;
}

AdminServerStatus AdminServerStatus::fromAdminStatus(
    const QJsonObject &object)
{
    return fromAdminStatus(object, AdminServerStatus());
}

AdminServerStatus AdminServerStatus::fromAdminStatus(
    const QJsonObject &object, const AdminServerStatus &base)
{
    AdminServerStatus status = base;
    const QString version =
        stringValue(object.value(QStringLiteral("version")));
    if (!version.isEmpty()) {
        status.version = version;
    }
    if (object.value(QStringLiteral("protocol")).isDouble()) {
        status.protocol = object.value(QStringLiteral("protocol")).toInt();
    }
    const QString epoch =
        stringValue(object.value(QStringLiteral("server_epoch")));
    if (!epoch.isEmpty()) {
        status.serverEpoch = epoch;
    }
    status.status = stringValue(object.value(QStringLiteral("status")));
    status.uptimeSeconds =
        object.value(QStringLiteral("uptime_seconds")).toInt();
    status.time = stringValue(object.value(QStringLiteral("time")));
    status.db = stringValue(object.value(QStringLiteral("db")));
    status.storage = stringValue(object.value(QStringLiteral("storage")));
    const QJsonObject disk =
        object.value(QStringLiteral("disk")).toObject();
    status.diskFreeBytes =
        int64Value(disk.value(QStringLiteral("free_bytes")));
    return status;
}

AdminServerStatus AdminServerStatus::fromHealth(const QJsonObject &object)
{
    return fromHealth(object, AdminServerStatus());
}

AdminServerStatus AdminServerStatus::fromHealth(
    const QJsonObject &object, const AdminServerStatus &base)
{
    AdminServerStatus status = base;
    const QJsonObject nested =
        object.value(QStringLiteral("server")).toObject();
    const QString name = stringValue(object.value(QStringLiteral("name")));
    if (!name.isEmpty()) {
        status.name = name;
    } else if (!nested.isEmpty()) {
        status.name = stringValue(nested.value(QStringLiteral("name")));
    }
    const QString version =
        stringValue(object.value(QStringLiteral("version")));
    if (!version.isEmpty()) {
        status.version = version;
    } else if (!nested.isEmpty()) {
        status.version = stringValue(nested.value(QStringLiteral("version")));
    }
    if (object.value(QStringLiteral("protocol")).isDouble()) {
        status.protocol =
            object.value(QStringLiteral("protocol")).toInt();
    } else if (nested.value(QStringLiteral("protocol")).isDouble()) {
        status.protocol =
            nested.value(QStringLiteral("protocol")).toInt();
    }
    const QString epoch =
        stringValue(object.value(QStringLiteral("server_epoch")));
    if (!epoch.isEmpty()) {
        status.serverEpoch = epoch;
    } else if (!nested.isEmpty()) {
        status.serverEpoch =
            stringValue(nested.value(QStringLiteral("server_epoch")));
    }
    status.status = stringValue(object.value(QStringLiteral("status")));
    status.time = stringValue(object.value(QStringLiteral("time")));
    status.db = stringValue(object.value(QStringLiteral("db")));
    status.storage = stringValue(object.value(QStringLiteral("storage")));
    status.websocketConnections =
        object.value(QStringLiteral("websocket_connections")).toInt();
    status.diskFreeBytes =
        int64Value(object.value(QStringLiteral("disk_free_bytes")));
    status.uptimeSeconds =
        object.value(QStringLiteral("uptime_seconds")).toInt();
    return status;
}

AdminServerStatus AdminServerStatus::fromServerInfo(
    const QJsonObject &object)
{
    return fromServerInfo(object, AdminServerStatus());
}

AdminServerStatus AdminServerStatus::fromServerInfo(
    const QJsonObject &object, const AdminServerStatus &base)
{
    AdminServerStatus status = base;
    const QString name = stringValue(object.value(QStringLiteral("name")));
    if (!name.isEmpty()) {
        status.name = name;
    }
    const QString version =
        stringValue(object.value(QStringLiteral("version")));
    if (!version.isEmpty()) {
        status.version = version;
    }
    if (object.value(QStringLiteral("protocol")).isDouble()) {
        status.protocol = object.value(QStringLiteral("protocol")).toInt();
    }
    const QString epoch =
        stringValue(object.value(QStringLiteral("server_epoch")));
    if (epoch.isEmpty()) {
        status.serverEpoch =
            stringValue(object.value(QStringLiteral("epoch")));
    } else {
        status.serverEpoch = epoch;
    }
    const QString timezone =
        stringValue(object.value(QStringLiteral("timezone")));
    if (!timezone.isEmpty()) {
        status.timezone = timezone;
    }
    const QString time = stringValue(object.value(QStringLiteral("time")));
    if (!time.isEmpty()) {
        status.time = time;
    }
    return status;
}

ChatMember ChatMember::fromJson(const QJsonObject &object)
{
    ChatMember member;
    member.userId = stringValue(object.value(QStringLiteral("user_id")));
    member.role = stringValue(object.value(QStringLiteral("role")));
    member.lastReadSeq =
        int64Value(object.value(QStringLiteral("last_read_seq")));
    if (object.value(QStringLiteral("user")).isObject()) {
        member.user = UserSummary::fromJson(
            object.value(QStringLiteral("user")).toObject());
    }
    return member;
}

QJsonObject ChatMember::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("user_id"), userId);
    object.insert(QStringLiteral("role"), role);
    object.insert(QStringLiteral("last_read_seq"),
                  static_cast<double>(lastReadSeq));
    if (user.isValid()) {
        object.insert(QStringLiteral("user"), user.toJson());
    }
    return object;
}

Message Message::fromJson(const QJsonObject &object)
{
    Message message;
    message.id = stringValue(object.value(QStringLiteral("id")));
    message.chatId = stringValue(object.value(QStringLiteral("chat_id")));
    message.seq = int64Value(object.value(QStringLiteral("seq")));
    message.senderId = stringValue(object.value(QStringLiteral("sender_id")));
    message.type = stringValue(object.value(QStringLiteral("type")));
    if (message.type.isEmpty()) {
        message.type = QStringLiteral("text");
    }
    message.text = stringValue(object.value(QStringLiteral("text")));
    message.replyToId = stringValue(object.value(QStringLiteral("reply_to_id")));
    message.clientMsgId =
        stringValue(object.value(QStringLiteral("client_msg_id")));
    message.taskId = stringValue(object.value(QStringLiteral("task_id")));
    if (object.value(QStringLiteral("task")).isObject()) {
        message.task = Task::fromJson(
            object.value(QStringLiteral("task")).toObject());
        message.hasTask = message.task.isValid();
        if (message.taskId.isEmpty()) {
            message.taskId = message.task.id;
        }
    }
    message.createdAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("created_at"))));
    if (message.createdAtMs == 0) {
        message.createdAtMs = int64Value(
            object.value(QStringLiteral("created_at_ms")));
    }
    message.editedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("edited_at"))));
    if (message.editedAtMs == 0) {
        message.editedAtMs = int64Value(
            object.value(QStringLiteral("edited_at_ms")));
    }
    message.deletedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("deleted_at"))));
    if (message.deletedAtMs == 0) {
        message.deletedAtMs = int64Value(
            object.value(QStringLiteral("deleted_at_ms")));
    }

    const QJsonValue attachments = object.value(QStringLiteral("attachments"));
    if (attachments.isArray()) {
        const QJsonArray attachmentArray = attachments.toArray();
        message.attachments.reserve(attachmentArray.size());
        for (const QJsonValue &value : attachmentArray) {
            if (!value.isObject()) {
                continue;
            }
            const Attachment attachment =
                Attachment::fromJson(value.toObject());
            if (attachment.isValid()) {
                message.attachments.append(attachment);
            }
        }
        message.attachmentCount = message.attachments.size();
    } else {
        message.attachmentCount =
            object.value(QStringLiteral("attachment_count")).toInt();
    }
    return message;
}

QJsonObject Message::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("chat_id"), chatId);
    object.insert(QStringLiteral("seq"), static_cast<double>(seq));
    object.insert(QStringLiteral("sender_id"), senderId);
    object.insert(QStringLiteral("type"), type);
    object.insert(QStringLiteral("text"), text);
    object.insert(QStringLiteral("reply_to_id"), replyToId);
    object.insert(QStringLiteral("client_msg_id"), clientMsgId);
    if (!taskId.isEmpty()) {
        object.insert(QStringLiteral("task_id"), taskId);
    }
    if (hasTask) {
        object.insert(QStringLiteral("task"), task.toJson());
    }
    object.insert(QStringLiteral("created_at_ms"),
                  static_cast<double>(createdAtMs));
    object.insert(QStringLiteral("edited_at_ms"),
                  static_cast<double>(editedAtMs));
    object.insert(QStringLiteral("deleted_at_ms"),
                  static_cast<double>(deletedAtMs));
    object.insert(QStringLiteral("attachment_count"), attachmentCount);
    QJsonArray attachmentArray;
    for (const Attachment &attachment : attachments) {
        attachmentArray.append(attachment.toJson());
    }
    object.insert(QStringLiteral("attachments"), attachmentArray);
    return object;
}

Chat Chat::fromJson(const QJsonObject &object)
{
    Chat chat;
    chat.id = stringValue(object.value(QStringLiteral("id")));
    chat.type = stringValue(object.value(QStringLiteral("type")));
    chat.title = stringValue(object.value(QStringLiteral("title")));
    chat.ownerId = stringValue(object.value(QStringLiteral("owner_id")));
    chat.unreadCount = object.value(QStringLiteral("unread_count")).toInt();
    chat.lastReadSeq =
        int64Value(object.value(QStringLiteral("last_read_seq")));
    chat.pinned = object.value(QStringLiteral("pinned")).toBool();
    chat.pinnedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("pinned_at"))));
    if (chat.pinnedAtMs == 0) {
        chat.pinnedAtMs = int64Value(
            object.value(QStringLiteral("pinned_at_ms")));
    }
    chat.lastMessageAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("last_message_at"))));
    if (chat.lastMessageAtMs == 0) {
        chat.lastMessageAtMs = int64Value(
            object.value(QStringLiteral("last_message_at_ms")));
    }
    chat.createdAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("created_at"))));
    if (chat.createdAtMs == 0) {
        chat.createdAtMs = int64Value(
            object.value(QStringLiteral("created_at_ms")));
    }
    chat.updatedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("updated_at"))));
    if (chat.updatedAtMs == 0) {
        chat.updatedAtMs = int64Value(
            object.value(QStringLiteral("updated_at_ms")));
    }

    const QJsonValue members = object.value(QStringLiteral("members"));
    if (members.isArray()) {
        const QJsonArray memberArray = members.toArray();
        chat.members.reserve(memberArray.size());
        for (const QJsonValue &value : memberArray) {
            if (value.isObject()) {
                chat.members.append(ChatMember::fromJson(value.toObject()));
            }
        }
    }

    const QJsonValue lastMessage = object.value(QStringLiteral("last_message"));
    if (lastMessage.isObject()) {
        chat.lastMessage = Message::fromJson(lastMessage.toObject());
        chat.hasLastMessage = true;
        if (chat.lastMessageAtMs == 0) {
            chat.lastMessageAtMs = chat.lastMessage.createdAtMs;
        }
    }
    return chat;
}

Chat Chat::fromEventJson(const QJsonObject &object)
{
    Chat chat;
    chat.id = stringValue(object.value(QStringLiteral("id")));
    chat.type = stringValue(object.value(QStringLiteral("type")));
    chat.title = stringValue(object.value(QStringLiteral("title")));
    chat.ownerId = stringValue(object.value(QStringLiteral("owner_id")));
    chat.pinned = object.value(QStringLiteral("pinned")).toBool();
    chat.lastMessageAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("last_message_at"))));
    chat.updatedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("updated_at"))));

    const QJsonValue members = object.value(QStringLiteral("members"));
    if (members.isArray()) {
        const QJsonArray memberArray = members.toArray();
        chat.members.reserve(memberArray.size());
        for (const QJsonValue &value : memberArray) {
            if (value.isObject()) {
                chat.members.append(ChatMember::fromJson(value.toObject()));
            }
        }
    }
    return chat;
}

QJsonObject Chat::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("type"), type);
    object.insert(QStringLiteral("title"), title);
    object.insert(QStringLiteral("owner_id"), ownerId);

    QJsonArray memberArray;
    for (const ChatMember &member : members) {
        memberArray.append(member.toJson());
    }
    object.insert(QStringLiteral("members"), memberArray);
    if (hasLastMessage) {
        object.insert(QStringLiteral("last_message"), lastMessage.toJson());
    }
    object.insert(QStringLiteral("last_message_at_ms"),
                  static_cast<double>(lastMessageAtMs));
    object.insert(QStringLiteral("unread_count"), unreadCount);
    object.insert(QStringLiteral("last_read_seq"),
                  static_cast<double>(lastReadSeq));
    object.insert(QStringLiteral("pinned"), pinned);
    object.insert(QStringLiteral("pinned_at_ms"),
                  static_cast<double>(pinnedAtMs));
    object.insert(QStringLiteral("created_at_ms"),
                  static_cast<double>(createdAtMs));
    object.insert(QStringLiteral("updated_at_ms"),
                  static_cast<double>(updatedAtMs));
    return object;
}

QString Chat::displayTitle(const QString &currentUserId) const
{
    if (type == QStringLiteral("saved")) {
        return QStringLiteral("Избранное");
    }

    const QString trimmedTitle = title.trimmed();
    if (!trimmedTitle.isEmpty()) {
        return trimmedTitle;
    }

    if (type == QStringLiteral("direct")) {
        for (const ChatMember &member : members) {
            if (member.userId != currentUserId && member.user.isValid()) {
                return member.user.displayName();
            }
        }
        return QStringLiteral("Личный чат");
    }

    if (type == QStringLiteral("group")) {
        return QStringLiteral("Группа (%1)").arg(members.size());
    }
    return QStringLiteral("Чат");
}

const ChatMember *Chat::memberFor(const QString &userId) const
{
    for (const ChatMember &member : members) {
        if (member.userId == userId) {
            return &member;
        }
    }
    return nullptr;
}

qint64 Chat::sortTimestamp() const
{
    return qMax(lastMessageAtMs, updatedAtMs);
}

EventEnvelope EventEnvelope::fromJson(const QJsonObject &object)
{
    EventEnvelope event;
    event.seq = int64Value(object.value(QStringLiteral("seq")));
    event.type = stringValue(object.value(QStringLiteral("type")));
    event.ts = stringValue(object.value(QStringLiteral("ts")));
    event.data = object.value(QStringLiteral("data")).toObject();
    return event;
}

UploadSession UploadSession::fromJson(const QJsonObject &object)
{
    UploadSession session;
    session.id = stringValue(object.value(QStringLiteral("id")));
    session.userId = stringValue(object.value(QStringLiteral("user_id")));
    session.filename = stringValue(object.value(QStringLiteral("filename")));
    session.size = int64Value(object.value(QStringLiteral("size")));
    session.sha256 = stringValue(object.value(QStringLiteral("sha256")));
    session.mime = stringValue(object.value(QStringLiteral("mime")));
    session.chunkSize = int64Value(object.value(QStringLiteral("chunk_size")));
    session.receivedBytes =
        int64Value(object.value(QStringLiteral("received_bytes")));
    session.reservedBytes =
        int64Value(object.value(QStringLiteral("reserved_bytes")));
    session.status = stringValue(object.value(QStringLiteral("status")));
    session.createdAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("created_at"))));
    session.expiresAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("expires_at"))));
    session.completedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("completed_at"))));
    session.attachmentId =
        stringValue(object.value(QStringLiteral("attachment_id")));
    return session;
}

QJsonObject UploadSession::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("user_id"), userId);
    object.insert(QStringLiteral("filename"), filename);
    object.insert(QStringLiteral("size"), static_cast<double>(size));
    object.insert(QStringLiteral("sha256"), sha256);
    object.insert(QStringLiteral("mime"), mime);
    object.insert(QStringLiteral("chunk_size"), static_cast<double>(chunkSize));
    object.insert(QStringLiteral("received_bytes"),
                  static_cast<double>(receivedBytes));
    object.insert(QStringLiteral("reserved_bytes"),
                  static_cast<double>(reservedBytes));
    object.insert(QStringLiteral("status"), status);
    object.insert(QStringLiteral("created_at_ms"),
                  static_cast<double>(createdAtMs));
    object.insert(QStringLiteral("expires_at_ms"),
                  static_cast<double>(expiresAtMs));
    object.insert(QStringLiteral("completed_at_ms"),
                  static_cast<double>(completedAtMs));
    object.insert(QStringLiteral("attachment_id"), attachmentId);
    return object;
}

SavedItem SavedItem::fromJson(const QJsonObject &object)
{
    SavedItem item;
    item.id = stringValue(object.value(QStringLiteral("id")));
    item.userId = stringValue(object.value(QStringLiteral("user_id")));
    item.messageId = stringValue(object.value(QStringLiteral("message_id")));
    item.attachmentId =
        stringValue(object.value(QStringLiteral("attachment_id")));
    item.createdAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("created_at"))));
    if (item.createdAtMs == 0) {
        item.createdAtMs = int64Value(
            object.value(QStringLiteral("created_at_ms")));
    }
    item.protectedFlag = object.value(QStringLiteral("protected")).toBool();
    item.retentionNotice =
        stringValue(object.value(QStringLiteral("retention_notice")));
    if (object.value(QStringLiteral("message")).isObject()) {
        item.message = Message::fromJson(
            object.value(QStringLiteral("message")).toObject());
        item.hasMessage = !item.message.id.isEmpty();
        if (item.messageId.isEmpty()) {
            item.messageId = item.message.id;
        }
    }
    if (object.value(QStringLiteral("attachment")).isObject()) {
        item.attachment = Attachment::fromJson(
            object.value(QStringLiteral("attachment")).toObject());
        item.hasAttachment = item.attachment.isValid();
        if (item.attachmentId.isEmpty()) {
            item.attachmentId = item.attachment.id;
        }
    }
    return item;
}

QJsonObject SavedItem::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("user_id"), userId);
    object.insert(QStringLiteral("message_id"), messageId);
    object.insert(QStringLiteral("attachment_id"), attachmentId);
    object.insert(QStringLiteral("created_at_ms"),
                  static_cast<double>(createdAtMs));
    object.insert(QStringLiteral("protected"), protectedFlag);
    object.insert(QStringLiteral("retention_notice"), retentionNotice);
    if (hasMessage) {
        object.insert(QStringLiteral("message"), message.toJson());
    }
    if (hasAttachment) {
        object.insert(QStringLiteral("attachment"), attachment.toJson());
    }
    return object;
}
