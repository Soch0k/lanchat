#pragma once

#include <QJsonObject>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

// Разбор ISO-8601 из протокола в миллисекунды UTC. 0 — дата отсутствует.
qint64 parseIsoTimestamp(const QString &text);

// Ежегодная серверная очистка (history.pruned) оставляет в каждом чате
// ровно столько последних сообщений. Клиент применяет тот же лимит к кэшу.
constexpr int kHistoryKeepMessages = 10;

// Размер в байтах для UI: «12,3 МБ». 1 КБ = 1024 байта.
QString formatByteSize(qint64 bytes);

// Публичные метаданные вложения. Путь к blob'у и blob_id клиенту не отдаются.
struct Attachment
{
    QString id;
    QString messageId;
    QString filename;
    QString mime;
    qint64 size = 0;
    QString sha256;
    QString kind = QStringLiteral("file");
    int width = 0;
    int height = 0;
    bool thumbnailAvailable = false;
    QString uploadedBy;
    qint64 linkedAtMs = 0;
    qint64 createdAtMs = 0;
    qint64 deletedAtMs = 0;
    QString deletedReason;
    bool protectedFlag = false;
    bool savedReference = false;

    bool isValid() const { return !id.isEmpty(); }
    bool isDeleted() const { return deletedAtMs > 0; }
    bool isImage() const;
    QString displayName() const;

    static Attachment fromJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

// Запись истории задания (task_events в контракте). payload — произвольный
// JSON, новые поля не ломают разбор.
struct TaskEvent
{
    QString id;
    QString taskId;
    QString actorId;
    QString type;
    QJsonObject payload;
    qint64 createdAtMs = 0;

    bool isValid() const { return !id.isEmpty() || !type.isEmpty(); }

    static TaskEvent fromJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

// Задание (поручение). dueDate — ISO-дата YYYY-MM-DD без времени, только для
// priority=deadline. overdue приходит с сервера, но UI пересчитывает его
// локально для устойчивости к старым ответам.
struct Task
{
    QString id;
    QString chatId;
    QString sourceMessageId;
    QString creatorId;
    QString assigneeId;
    QString title;
    QString description;
    QString priority = QStringLiteral("normal");
    QString dueDate;
    QString status = QStringLiteral("new");
    qint64 createdAtMs = 0;
    qint64 updatedAtMs = 0;
    qint64 completedAtMs = 0;
    qint64 cancelledAtMs = 0;
    bool overdue = false;
    QString taskCardMessageId;
    QVector<Attachment> attachments;
    QVector<TaskEvent> events;
    qint64 lastEventSeq = 0;

    bool isValid() const { return !id.isEmpty() && !title.isEmpty(); }
    bool isTerminal() const
    {
        return status == QStringLiteral("done")
            || status == QStringLiteral("cancelled");
    }

    static Task fromJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

struct UserSummary
{
    QString id;
    QString username;
    QString fullName;
    QString position;
    QString role;
    QString status;

    bool isValid() const { return !id.isEmpty(); }
    QString displayName() const;

    static UserSummary fromJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

// Расширенная карточка для админ-панели. `User` в контракте содержит
// workplace/department объектами, поэтому сохраняем и id, и название.
// RDP-поля приходят только из /admin/users/{id}/support (или из расширенного
// ответа сервера); менять их админ не может — это opt-in пользователя.
struct AdminUser
{
    QString id;
    QString username;
    QString fullName;
    QString position;
    QString role;
    QString status;
    QString workplaceId;
    QString workplaceName;
    QString departmentId;
    QString departmentName;
    QString managerId;
    QString email;
    QString phone;
    QString rdpHost;
    int rdpPort = 3389;
    bool rdpEnabled = false;
    QString hostname;
    QString lastIp;
    qint64 createdAtMs = 0;
    qint64 updatedAtMs = 0;
    qint64 lastSeenAtMs = 0;

    bool isValid() const { return !id.isEmpty(); }
    bool isActive() const { return status == QStringLiteral("active"); }
    QString displayName() const;
    QString initials() const;

    static AdminUser fromJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

// Черновик создания/редактирования. Пароль сюда не входит: он передаётся
// отдельно и никогда не сохраняется в объекте пользователя.
struct AdminUserDraft
{
    QString username;
    QString fullName;
    QString position;
    // В текущем сервере workplace/department — строки-справочники. Если
    // введён UUID, дополнительно отправляется workplace_id/department_id
    // для совместимости с черновиком OpenAPI.
    QString workplace;
    QString department;
    QString role = QStringLiteral("employee");
    QString managerId;
    QString email;
    QString phone;

    QJsonObject toCreateJson() const;
    QJsonObject toPatch(const AdminUser &current) const;
};

struct StorageSettings
{
    qint64 quotaBytes = 0;
    qint64 dailyExtraQuotaBytes = 0;
    qint64 quotaEffectiveToday = 0;
    qint64 cleanupBytes = 0;
    QString timezone;
    bool diskPressureCleanup = true;
    bool protectActiveTasks = true;
    int taskGraceDays = 0;
    int taskProtectionMaxDays = 30;
    qint64 maxFileBytes = 0;
    qint64 maxReservedBytesPerUser = 0;
    int uploadSessionTtlSeconds = 86400;
    QString diskReserveMode = QStringLiteral("auto");
    qint64 diskReserveBytes = 0;
    QStringList blockedExtensions;
    bool clamavEnabled = false;
    qint64 volumeBytes = 0;
    double qPlusEVolumeRatio = 0.0;
    bool uploadsBlocked = false;
    QStringList warnings;
    qint64 updatedAtMs = 0;

    bool isValid() const { return quotaBytes > 0; }
    static StorageSettings fromJson(const QJsonObject &object);
    QJsonObject toUpdateJson() const;
};

struct StorageUsage
{
    qint64 quotaBytes = 0;
    qint64 dailyExtraQuotaBytes = 0;
    qint64 quotaEffectiveToday = 0;
    qint64 cleanupBytes = 0;
    qint64 usedBytes = 0;
    qint64 reservedBytes = 0;
    qint64 effectiveUsedBytes = 0;
    qint64 protectedBytes = 0;
    qint64 savedBytes = 0;
    qint64 diskTotalBytes = 0;
    qint64 diskFreeBytes = 0;
    qint64 diskReserveBytes = 0;
    double volumeUsedRatio = 0.0;
    double qPlusEVolumeRatio = 0.0;
    bool uploadsBlocked = false;
    QString blockReason;
    bool protectedOverQuota = false;
    bool cleanupRunning = false;
    qint64 lastCleanupAtMs = 0;
    qint64 nextCleanupAtMs = 0;
    qint64 checkedAtMs = 0;

    static StorageUsage fromJson(const QJsonObject &object);
};

struct CleanupRun
{
    QString id;
    QString trigger;
    QString status;
    qint64 startedAtMs = 0;
    qint64 finishedAtMs = 0;
    qint64 usageBeforeBytes = 0;
    qint64 usageAfterBytes = 0;
    qint64 freedBytes = 0;
    int deletedBlobs = 0;
    int deletedAttachments = 0;
    qint64 skippedProtectedBytes = 0;
    QString error;

    bool isValid() const { return !id.isEmpty(); }
    static CleanupRun fromJson(const QJsonObject &object);
};

struct AuditEntry
{
    QString id;
    qint64 tsMs = 0;
    QString actorId;
    QString actorUsername;
    QString action;
    QString targetType;
    QString targetId;
    QString ipAddress;
    QString requestId;
    QJsonObject details;

    bool isValid() const { return !id.isEmpty() || !action.isEmpty(); }
    static AuditEntry fromJson(const QJsonObject &object);
};

// Сессия/устройство пользователя для admin-панели.
// GET /admin/users/{id}/sessions.
struct AdminSession
{
    QString id;
    QString userId;
    QString deviceName;
    QString platform;
    QString appVersion;
    QString ipAddress;
    QString hostname;
    qint64 createdAtMs = 0;
    qint64 lastSeenAtMs = 0;
    qint64 expiresAtMs = 0;
    qint64 revokedAtMs = 0;
    QString revokedReason;
    bool current = false;

    bool isValid() const { return !id.isEmpty(); }
    bool isRevoked() const { return revokedAtMs > 0; }
    QString statusLabel() const;

    static AdminSession fromJson(const QJsonObject &object);
};

// Сводный статус из GET /admin/status, GET /health и GET /server/info.
// Показывает операционное состояние, не открывая чужих данных.
struct AdminServerStatus
{
    QString name;
    QString version;
    int protocol = 0;
    QString serverEpoch;
    QString timezone;
    QString time;
    QString status;
    int uptimeSeconds = 0;
    QString db;
    QString storage;
    int websocketConnections = 0;
    qint64 diskFreeBytes = 0;

    static AdminServerStatus fromHealth(const QJsonObject &object);
    static AdminServerStatus fromHealth(const QJsonObject &object,
                                        const AdminServerStatus &base);
    static AdminServerStatus fromServerInfo(const QJsonObject &object);
    static AdminServerStatus fromServerInfo(const QJsonObject &object,
                                            const AdminServerStatus &base);
    // GET /admin/status: disk.free_bytes, uptime, db/storage/epoch.
    static AdminServerStatus fromAdminStatus(const QJsonObject &object);
    static AdminServerStatus fromAdminStatus(const QJsonObject &object,
                                             const AdminServerStatus &base);
};

struct ChatMember
{
    QString userId;
    QString role;
    qint64 lastReadSeq = 0;
    UserSummary user;

    static ChatMember fromJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

struct Message
{
    QString id;
    QString chatId;
    qint64 seq = 0;
    QString senderId;
    QString type = QStringLiteral("text");
    QString text;
    QString replyToId;
    QString clientMsgId;
    qint64 createdAtMs = 0;
    qint64 editedAtMs = 0;
    qint64 deletedAtMs = 0;
    int attachmentCount = 0;
    QVector<Attachment> attachments;
    QString taskId;
    Task task;
    bool hasTask = false;

    bool isDeleted() const { return deletedAtMs > 0; }
    bool isPending() const { return seq <= 0; }
    bool isValid() const { return !id.isEmpty(); }

    static Message fromJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

struct Chat
{
    QString id;
    QString type;
    QString title;
    QString ownerId;
    QVector<ChatMember> members;
    Message lastMessage;
    bool hasLastMessage = false;
    qint64 lastMessageAtMs = 0;
    int unreadCount = 0;
    qint64 lastReadSeq = 0;
    bool pinned = false;
    qint64 pinnedAtMs = 0;
    qint64 createdAtMs = 0;
    qint64 updatedAtMs = 0;

    bool isValid() const { return !id.isEmpty(); }
    QString displayTitle(const QString &currentUserId) const;
    const ChatMember *memberFor(const QString &userId) const;
    qint64 sortTimestamp() const;

    static Chat fromJson(const QJsonObject &object);
    // Событие chat.created/chat.updated содержит неполный EventChat.
    static Chat fromEventJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

struct SyncState
{
    QString serverEpoch;
    qint64 lastSeq = 0;
};

struct EventEnvelope
{
    qint64 seq = 0;
    QString type;
    QString ts;
    QJsonObject data;

    static EventEnvelope fromJson(const QJsonObject &object);
};

struct SyncResult
{
    QVector<EventEnvelope> events;
    qint64 nextSeq = 0;
    bool hasMore = false;
    QString serverEpoch;
    qint64 snapshotSeq = 0;
    QString serverTime;
};

// Сессия загрузки из POST /uploads. Используется только во время upload.
struct UploadSession
{
    QString id;
    QString userId;
    QString filename;
    qint64 size = 0;
    QString sha256;
    QString mime;
    qint64 chunkSize = 0;
    qint64 receivedBytes = 0;
    qint64 reservedBytes = 0;
    QString status;
    qint64 createdAtMs = 0;
    qint64 expiresAtMs = 0;
    qint64 completedAtMs = 0;
    QString attachmentId;

    bool isValid() const { return !id.isEmpty(); }

    static UploadSession fromJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

// Элемент «Избранного». Не protected: файл может быть удалён автоочисткой.
struct SavedItem
{
    QString id;
    QString userId;
    QString messageId;
    QString attachmentId;
    qint64 createdAtMs = 0;
    bool protectedFlag = false;
    QString retentionNotice;
    Message message;
    bool hasMessage = false;
    Attachment attachment;
    bool hasAttachment = false;

    bool isValid() const { return !id.isEmpty(); }

    static SavedItem fromJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

// Сообщение, ожидающее отправки. Outbox живёт в памяти процесса.
struct PendingMessage
{
    QString clientMsgId;
    QString chatId;
    QString text;
    QString replyToId;
    QStringList attachmentIds;
    QVector<Attachment> attachments;
    qint64 createdAtMs = 0;
    int attempts = 0;
    qint64 nextAttemptMs = 0;
    bool permanentFailure = false;
    QString lastError;
};

Q_DECLARE_METATYPE(UserSummary)
Q_DECLARE_METATYPE(Attachment)
Q_DECLARE_METATYPE(Task)
Q_DECLARE_METATYPE(TaskEvent)
Q_DECLARE_METATYPE(QVector<Task>)
Q_DECLARE_METATYPE(Message)
Q_DECLARE_METATYPE(Chat)
Q_DECLARE_METATYPE(SyncResult)
Q_DECLARE_METATYPE(UploadSession)
Q_DECLARE_METATYPE(SavedItem)
Q_DECLARE_METATYPE(QVector<SavedItem>)
Q_DECLARE_METATYPE(AdminUser)
Q_DECLARE_METATYPE(AdminUserDraft)
Q_DECLARE_METATYPE(AdminSession)
Q_DECLARE_METATYPE(QVector<AdminSession>)
Q_DECLARE_METATYPE(QVector<AdminUser>)
Q_DECLARE_METATYPE(StorageSettings)
Q_DECLARE_METATYPE(StorageUsage)
Q_DECLARE_METATYPE(CleanupRun)
Q_DECLARE_METATYPE(AuditEntry)
Q_DECLARE_METATYPE(QVector<AuditEntry>)
Q_DECLARE_METATYPE(AdminServerStatus)
