#include "apiclient.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QSysInfo>
#include <QUrlQuery>
#include <QtGlobal>

namespace {

QString apiPath(const QString &suffix)
{
    return QStringLiteral("/api/v1") + suffix;
}

QString queryParameters(const QList<QPair<QString, QString>> &parameters)
{
    QUrlQuery query;
    for (const auto &parameter : parameters) {
        if (!parameter.second.isEmpty()) {
            query.addQueryItem(parameter.first, parameter.second);
        }
    }
    if (query.isEmpty()) {
        return QString();
    }
    return QStringLiteral("?") + query.query(QUrl::FullyEncoded);
}

QVector<Chat> parseChats(const QJsonObject &object)
{
    QVector<Chat> chats;
    const QJsonArray items = object.value(QStringLiteral("items")).toArray();
    chats.reserve(items.size());
    for (const QJsonValue &value : items) {
        if (value.isObject()) {
            Chat chat = Chat::fromJson(value.toObject());
            if (chat.isValid()) {
                chats.append(chat);
            }
        }
    }
    return chats;
}

QVector<Message> parseMessages(const QJsonObject &object)
{
    QVector<Message> messages;
    const QJsonArray items = object.value(QStringLiteral("items")).toArray();
    messages.reserve(items.size());
    for (const QJsonValue &value : items) {
        if (value.isObject()) {
            Message message = Message::fromJson(value.toObject());
            if (!message.id.isEmpty()) {
                messages.append(message);
            }
        }
    }
    return messages;
}

QVector<UserSummary> parseUsers(const QJsonObject &object)
{
    QVector<UserSummary> users;
    const QJsonArray items = object.value(QStringLiteral("items")).toArray();
    users.reserve(items.size());
    for (const QJsonValue &value : items) {
        if (value.isObject()) {
            UserSummary user = UserSummary::fromJson(value.toObject());
            if (user.isValid()) {
                users.append(user);
            }
        }
    }
    return users;
}

QString stringProperty(const QJsonObject &object, const QString &key)
{
    const QJsonValue value = object.value(key);
    return value.isString() ? value.toString() : QString();
}

qint64 int64Property(const QJsonObject &object, const QString &key,
                     qint64 fallback = 0)
{
    const QJsonValue value = object.value(key);
    if (value.isDouble()) {
        return static_cast<qint64>(value.toDouble());
    }
    return fallback;
}

} // namespace

ApiClient::ApiClient(QObject *parent)
    : QObject(parent)
    , m_manager(new QNetworkAccessManager(this))
{
}

QString ApiClient::serverUrl() const
{
    return m_baseUrl;
}

bool ApiClient::setServerUrl(const QString &url)
{
    const QString normalized = normalizeServerUrl(url);
    if (normalized.isEmpty()) {
        return false;
    }
    m_baseUrl = normalized;
    return true;
}

void ApiClient::setTimeoutMs(int ms)
{
    m_timeoutMs = qBound(1000, ms, 120000);
}

int ApiClient::timeoutMs() const
{
    return m_timeoutMs;
}

QString ApiClient::normalizeServerUrl(const QString &raw)
{
    QString text = raw.trimmed();
    if (text.isEmpty()) {
        return QString();
    }

    // «127.0.0.1:8080» и «localhost:8080» трактуем как http.
    if (!text.contains(QStringLiteral("://"))) {
        text.prepend(QStringLiteral("http://"));
    }

    QUrl url(text);
    if (!url.isValid() || url.host().isEmpty()) {
        return QString();
    }

    const QString scheme = url.scheme().toLower();
    if (scheme != QStringLiteral("http") && scheme != QStringLiteral("https")) {
        return QString();
    }
    if (!url.userName().isEmpty() || !url.password().isEmpty()) {
        return QString();
    }

    url.setScheme(scheme);
    url.setQuery(QString());
    url.setFragment(QString());

    QString path = url.path();
    while (path.endsWith(QLatin1Char('/'))) {
        path.chop(1);
    }
    // Протокол называет базой .../api/v1, но клиент добавляет этот префикс сам.
    // Если пользователь вставил полный URL из документации, не дублируем путь.
    if (path.endsWith(QStringLiteral("/api/v1"))) {
        path.chop(7);
        while (path.endsWith(QLatin1Char('/'))) {
            path.chop(1);
        }
    }
    url.setPath(path);

    return url.toString();
}

QUrl ApiClient::endpointUrl(const QString &path) const
{
    QString pathOnly = path;
    QString queryString;
    const int queryIndex = path.indexOf(QLatin1Char('?'));
    if (queryIndex >= 0) {
        pathOnly = path.left(queryIndex);
        queryString = path.mid(queryIndex + 1);
    }

    QUrl url(m_baseUrl);
    QString basePath = url.path();
    while (basePath.endsWith(QLatin1Char('/'))) {
        basePath.chop(1);
    }
    url.setPath(basePath + pathOnly);
    if (!queryString.isEmpty()) {
        url.setQuery(QUrlQuery(queryString));
    } else {
        url.setQuery(QString());
    }
    return url;
}

QNetworkRequest ApiClient::buildRequest(const QString &path, bool authenticated) const
{
    QNetworkRequest request(endpointUrl(path));
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("LanChatModern/%1 (Qt %2)")
                          .arg(QCoreApplication::applicationVersion(),
                               QString::fromLatin1(qVersion())));
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("X-Protocol-Version", "2");
    request.setRawHeader("X-Client-Version",
                         QCoreApplication::applicationVersion().toUtf8());
    request.setTransferTimeout(m_timeoutMs);

    if (authenticated && !m_accessToken.isEmpty()) {
        request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());
    }
    return request;
}

void ApiClient::send(QNetworkReply *reply, const QString &operation,
                     const QVariantMap &context)
{
    reply->setProperty("operation", operation);
    for (auto it = context.cbegin(); it != context.cend(); ++it) {
        reply->setProperty(it.key().toUtf8().constData(), it.value());
    }

    connect(reply, &QNetworkReply::finished, this, [this, reply, operation]() {
        handleReply(reply, operation);
    });
}

bool ApiClient::ensureSession(const QString &operation)
{
    if (m_baseUrl.isEmpty()) {
        emit requestFailed(operation, QStringLiteral("Адрес сервера не задан."));
        emit requestFailedDetailed(operation,
                                   QStringLiteral("Адрес сервера не задан."),
                                   QStringLiteral("VALIDATION"), 0);
        return false;
    }
    if (m_accessToken.isEmpty()) {
        const QString message =
            QStringLiteral("Нет активной сессии. Войдите заново.");
        emit requestFailed(operation, message);
        emit requestFailedDetailed(operation, message,
                                   QStringLiteral("AUTH_EXPIRED"), 401);
        emit unauthorized(operation);
        return false;
    }
    return true;
}

void ApiClient::checkHealth()
{
    if (m_baseUrl.isEmpty()) {
        emit requestFailed(QStringLiteral("health"),
                           QStringLiteral("Адрес сервера не задан."));
        return;
    }

    QNetworkReply *reply =
        m_manager->get(buildRequest(apiPath(QStringLiteral("/health")), false));
    send(reply, QStringLiteral("health"));
}

void ApiClient::login(const QString &username, const QString &password)
{
    if (m_baseUrl.isEmpty()) {
        emit requestFailed(QStringLiteral("login"),
                           QStringLiteral("Адрес сервера не задан."));
        return;
    }

    m_accessToken.clear();
    m_refreshToken.clear();

    QJsonObject payload;
    payload.insert(QStringLiteral("username"), username);
    payload.insert(QStringLiteral("password"), password);

    QString deviceName = QSysInfo::machineHostName().trimmed();
    if (deviceName.isEmpty()) {
        deviceName = QStringLiteral("desktop");
    }
    payload.insert(QStringLiteral("device_name"), deviceName);

#if defined(Q_OS_WIN)
    payload.insert(QStringLiteral("platform"), QStringLiteral("windows"));
#elif defined(Q_OS_LINUX)
    payload.insert(QStringLiteral("platform"), QStringLiteral("linux"));
#else
    payload.insert(QStringLiteral("platform"), QStringLiteral("unknown"));
#endif

    payload.insert(QStringLiteral("app_version"),
                   QCoreApplication::applicationVersion());

    const QByteArray body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    QNetworkReply *reply = m_manager->post(
        buildRequest(apiPath(QStringLiteral("/auth/login")), false), body);
    send(reply, QStringLiteral("login"));
}

void ApiClient::fetchMe()
{
    if (!ensureSession(QStringLiteral("me"))) {
        return;
    }

    QNetworkReply *reply = m_manager->get(
        buildRequest(apiPath(QStringLiteral("/me")), true));
    send(reply, QStringLiteral("me"));
}

void ApiClient::logout()
{
    if (m_accessToken.isEmpty()) {
        clearSession();
        emit logoutSucceeded();
        return;
    }

    QJsonObject payload;
    if (!m_refreshToken.isEmpty()) {
        payload.insert(QStringLiteral("refresh_token"), m_refreshToken);
    }

    QNetworkReply *reply = m_manager->post(
        buildRequest(apiPath(QStringLiteral("/auth/logout")), true),
        QJsonDocument(payload).toJson(QJsonDocument::Compact));

    // Локальная сессия завершается сразу, даже если сервер недоступен.
    clearSession();
    send(reply, QStringLiteral("logout"));
}

void ApiClient::listChats(int limit, const QString &cursor)
{
    if (!ensureSession(QStringLiteral("listChats"))) {
        return;
    }

    const int safeLimit = qBound(1, limit, 100);
    const QString path = apiPath(QStringLiteral("/chats"))
        + queryParameters({
              {QStringLiteral("limit"), QString::number(safeLimit)},
              {QStringLiteral("cursor"), cursor},
          });
    QNetworkReply *reply = m_manager->get(buildRequest(path, true));
    send(reply, QStringLiteral("listChats"));
}

void ApiClient::createDirectChat(const QString &userId)
{
    if (!ensureSession(QStringLiteral("createDirectChat"))) {
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("type"), QStringLiteral("direct"));
    payload.insert(QStringLiteral("member_ids"), QJsonArray{userId});

    QNetworkReply *reply = m_manager->post(
        buildRequest(apiPath(QStringLiteral("/chats")), true),
        QJsonDocument(payload).toJson(QJsonDocument::Compact));
    send(reply, QStringLiteral("createDirectChat"),
         {{QStringLiteral("userId"), userId}});
}

void ApiClient::listMessages(const QString &chatId, const QString &beforeId,
                             int limit)
{
    if (!ensureSession(QStringLiteral("listMessages"))) {
        return;
    }
    if (chatId.isEmpty()) {
        emit requestFailed(QStringLiteral("listMessages"),
                           QStringLiteral("Чат не выбран."));
        return;
    }

    const int safeLimit = qBound(1, limit, 100);
    const QString path =
        apiPath(QStringLiteral("/chats/%1/messages").arg(chatId))
        + queryParameters({
              {QStringLiteral("before_id"), beforeId},
              {QStringLiteral("limit"), QString::number(safeLimit)},
          });
    QNetworkReply *reply = m_manager->get(buildRequest(path, true));
    send(reply, QStringLiteral("listMessages"),
         {{QStringLiteral("chatId"), chatId},
          {QStringLiteral("beforeId"), beforeId}});
}

void ApiClient::sendMessage(const QString &chatId, const QString &text,
                            const QString &clientMsgId,
                            const QString &replyToId)
{
    if (!ensureSession(QStringLiteral("sendMessage"))) {
        if (!clientMsgId.isEmpty()) {
            emit sendMessageFailed(
                chatId, clientMsgId,
                QStringLiteral("Нет активной сессии. Войдите заново."), false);
        }
        return;
    }
    if (chatId.isEmpty() || clientMsgId.isEmpty()) {
        emit requestFailed(QStringLiteral("sendMessage"),
                           QStringLiteral("Не указан чат или идентификатор сообщения."));
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("client_msg_id"), clientMsgId);
    payload.insert(QStringLiteral("text"), text);
    if (!replyToId.isEmpty()) {
        payload.insert(QStringLiteral("reply_to_id"), replyToId);
    }

    QNetworkReply *reply = m_manager->post(
        buildRequest(apiPath(QStringLiteral("/chats/%1/messages").arg(chatId)),
                     true),
        QJsonDocument(payload).toJson(QJsonDocument::Compact));
    send(reply, QStringLiteral("sendMessage"),
         {{QStringLiteral("chatId"), chatId},
          {QStringLiteral("clientMsgId"), clientMsgId}});
}

void ApiClient::markRead(const QString &chatId, qint64 lastReadSeq)
{
    if (!ensureSession(QStringLiteral("markRead"))) {
        return;
    }
    if (chatId.isEmpty() || lastReadSeq < 0) {
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("last_read_seq"),
                   static_cast<double>(lastReadSeq));

    QNetworkReply *reply = m_manager->post(
        buildRequest(apiPath(QStringLiteral("/chats/%1/read").arg(chatId)), true),
        QJsonDocument(payload).toJson(QJsonDocument::Compact));
    send(reply, QStringLiteral("markRead"),
         {{QStringLiteral("chatId"), chatId},
          {QStringLiteral("lastReadSeq"), lastReadSeq}});
}

void ApiClient::pinChat(const QString &chatId)
{
    if (!ensureSession(QStringLiteral("pinChat"))) {
        return;
    }
    if (chatId.isEmpty()) {
        return;
    }

    QNetworkReply *reply = m_manager->post(
        buildRequest(apiPath(QStringLiteral("/chats/%1/pin").arg(chatId)), true),
        QByteArray());
    send(reply, QStringLiteral("pinChat"), {{QStringLiteral("chatId"), chatId}});
}

void ApiClient::unpinChat(const QString &chatId)
{
    if (!ensureSession(QStringLiteral("unpinChat"))) {
        return;
    }
    if (chatId.isEmpty()) {
        return;
    }

    QNetworkReply *reply = m_manager->deleteResource(
        buildRequest(apiPath(QStringLiteral("/chats/%1/pin").arg(chatId)), true));
    send(reply, QStringLiteral("unpinChat"),
         {{QStringLiteral("chatId"), chatId}});
}

void ApiClient::sync(qint64 sinceSeq, const QString &serverEpoch, int limit)
{
    if (!ensureSession(QStringLiteral("sync"))) {
        return;
    }

    const int safeLimit = qBound(1, limit, 500);
    const QString path = apiPath(QStringLiteral("/sync"))
        + queryParameters({
              {QStringLiteral("since_seq"), QString::number(qMax<qint64>(0, sinceSeq))},
              {QStringLiteral("limit"), QString::number(safeLimit)},
              {QStringLiteral("server_epoch"), serverEpoch},
          });
    QNetworkReply *reply = m_manager->get(buildRequest(path, true));
    send(reply, QStringLiteral("sync"),
         {{QStringLiteral("sinceSeq"), sinceSeq}});
}

void ApiClient::getUsers(const QString &query, int limit)
{
    if (!ensureSession(QStringLiteral("getUsers"))) {
        return;
    }

    const int safeLimit = qBound(1, limit, 100);
    const QString path = apiPath(QStringLiteral("/users"))
        + queryParameters({
              {QStringLiteral("query"), query},
              {QStringLiteral("limit"), QString::number(safeLimit)},
          });
    QNetworkReply *reply = m_manager->get(buildRequest(path, true));
    send(reply, QStringLiteral("getUsers"));
}

void ApiClient::clearSession()
{
    m_accessToken.clear();
    m_refreshToken.clear();
}

bool ApiClient::hasSession() const
{
    return !m_accessToken.isEmpty();
}

QString ApiClient::accessToken() const
{
    return m_accessToken;
}

void ApiClient::handleReply(QNetworkReply *reply, const QString &operation)
{
    const QByteArray body = reply->readAll();
    const int httpStatus =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError networkError = reply->error();

    const QString chatId = reply->property("chatId").toString();
    const QString clientMsgId = reply->property("clientMsgId").toString();
    const QString beforeId = reply->property("beforeId").toString();
    const qint64 contextReadSeq =
        reply->property("lastReadSeq").toLongLong();

    reply->deleteLater();

    auto emitFailure = [&](const QString &message, const QString &code,
                           int status, bool retryable) {
        if (status == 401) {
            emit unauthorized(operation);
        }
        if (operation == QStringLiteral("sendMessage")
            && !clientMsgId.isEmpty()) {
            emit sendMessageFailed(chatId, clientMsgId, message, retryable);
        }
        emit requestFailedDetailed(operation, message, code, status);
        emit requestFailed(operation, message);
    };

    if (httpStatus >= 400) {
        QString code;
        const QString message = serverErrorMessage(httpStatus, body, &code);
        const bool retryable = httpStatus == 429 || httpStatus >= 500;
        emitFailure(message, code, httpStatus, retryable);
        return;
    }
    if (networkError != QNetworkReply::NoError) {
        const QString message = networkErrorMessage(networkError);
        emitFailure(message, QStringLiteral("NETWORK"), 0, true);
        return;
    }

    if (operation == QStringLiteral("logout")) {
        emit logoutSucceeded();
        return;
    }

    if (operation == QStringLiteral("unpinChat")) {
        emit chatUnpinned(chatId);
        return;
    }

    if (body.trimmed().isEmpty()) {
        if (operation == QStringLiteral("health")) {
            emit healthSucceeded(QJsonObject());
            return;
        }
        emitFailure(QStringLiteral("Сервер вернул пустой ответ."),
                    QStringLiteral("INVALID_RESPONSE"), httpStatus, false);
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        emitFailure(QStringLiteral("Некорректный ответ сервера: ожидался JSON-объект."),
                    QStringLiteral("INVALID_RESPONSE"), httpStatus, false);
        return;
    }

    const QJsonObject object = document.object();

    if (operation == QStringLiteral("login")) {
        const QString token = object.value(QStringLiteral("access_token")).toString();
        if (token.isEmpty()) {
            emitFailure(QStringLiteral("Сервер не вернул токен доступа."),
                        QStringLiteral("INVALID_RESPONSE"), httpStatus, false);
            return;
        }

        m_accessToken = token;
        m_refreshToken = object.value(QStringLiteral("refresh_token")).toString();
        emit loginSucceeded(object.value(QStringLiteral("user")).toObject(),
                            object.value(QStringLiteral("server")).toObject());
        return;
    }

    if (operation == QStringLiteral("health")) {
        emit healthSucceeded(object);
        return;
    }

    if (operation == QStringLiteral("me")) {
        const QJsonObject user = object.value(QStringLiteral("user")).isObject()
            ? object.value(QStringLiteral("user")).toObject()
            : object;
        emit meReceived(user);
        return;
    }

    QVariantMap context;
    context.insert(QStringLiteral("chatId"), chatId);
    context.insert(QStringLiteral("clientMsgId"), clientMsgId);
    context.insert(QStringLiteral("beforeId"), beforeId);
    context.insert(QStringLiteral("lastReadSeq"), contextReadSeq);
    parseSuccess(operation, object, context);
}

void ApiClient::parseSuccess(const QString &operation, const QJsonObject &object,
                             const QVariantMap &context)
{
    if (operation == QStringLiteral("listChats")) {
        emit chatsReceived(parseChats(object),
                           object.value(QStringLiteral("has_more")).toBool(),
                           stringProperty(object, QStringLiteral("next_cursor")));
        return;
    }

    if (operation == QStringLiteral("createDirectChat")) {
        const Chat chat = Chat::fromJson(object);
        if (!chat.isValid()) {
            emit requestFailedDetailed(operation,
                                       QStringLiteral("Сервер не вернул чат."),
                                       QStringLiteral("INVALID_RESPONSE"), 0);
            emit requestFailed(operation, QStringLiteral("Сервер не вернул чат."));
            return;
        }
        emit chatCreated(chat);
        return;
    }

    if (operation == QStringLiteral("listMessages")) {
        const QString chatId = context.value(QStringLiteral("chatId")).toString();
        const QString beforeId = context.value(QStringLiteral("beforeId")).toString();
        emit messagesReceived(chatId, beforeId, parseMessages(object),
                              object.value(QStringLiteral("has_more")).toBool());
        return;
    }

    if (operation == QStringLiteral("sendMessage")) {
        const QString chatId = context.value(QStringLiteral("chatId")).toString();
        const QString clientMsgId =
            context.value(QStringLiteral("clientMsgId")).toString();
        const Message message = Message::fromJson(object);
        if (message.id.isEmpty()) {
            emit sendMessageFailed(
                chatId, clientMsgId,
                QStringLiteral("Сервер не вернул отправленное сообщение."), false);
            emit requestFailed(operation,
                               QStringLiteral("Сервер не вернул отправленное сообщение."));
            return;
        }
        emit messageSent(chatId, message, clientMsgId);
        return;
    }

    if (operation == QStringLiteral("markRead")) {
        const QString chatId = object.value(QStringLiteral("chat_id")).toString().isEmpty()
            ? context.value(QStringLiteral("chatId")).toString()
            : object.value(QStringLiteral("chat_id")).toString();
        const qint64 lastReadSeq = int64Property(
            object, QStringLiteral("last_read_seq"),
            context.value(QStringLiteral("lastReadSeq")).toLongLong());
        emit chatRead(chatId, lastReadSeq);
        return;
    }

    if (operation == QStringLiteral("pinChat")) {
        const QString chatId = object.value(QStringLiteral("chat_id")).toString().isEmpty()
            ? context.value(QStringLiteral("chatId")).toString()
            : object.value(QStringLiteral("chat_id")).toString();
        qint64 pinnedAtMs = parseIsoTimestamp(
            stringProperty(object, QStringLiteral("pinned_at")));
        if (pinnedAtMs == 0) {
            pinnedAtMs = QDateTime::currentMSecsSinceEpoch();
        }
        const int position = object.value(QStringLiteral("position")).toInt();
        emit chatPinned(chatId, pinnedAtMs, position);
        return;
    }

    if (operation == QStringLiteral("sync")) {
        SyncResult result;
        result.nextSeq = int64Property(object, QStringLiteral("next_seq"));
        result.hasMore = object.value(QStringLiteral("has_more")).toBool();
        result.serverEpoch = stringProperty(object, QStringLiteral("server_epoch"));
        result.snapshotSeq = int64Property(object, QStringLiteral("snapshot_seq"));
        result.serverTime = stringProperty(object, QStringLiteral("server_time"));

        const QJsonArray events = object.value(QStringLiteral("events")).toArray();
        result.events.reserve(events.size());
        for (const QJsonValue &value : events) {
            if (value.isObject()) {
                result.events.append(EventEnvelope::fromJson(value.toObject()));
            }
        }
        emit syncReceived(result);
        return;
    }

    if (operation == QStringLiteral("getUsers")) {
        emit usersReceived(parseUsers(object),
                           object.value(QStringLiteral("has_more")).toBool());
        return;
    }
}

QString ApiClient::serverErrorMessage(int httpStatus, const QByteArray &body,
                                      QString *codeOut)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);

    QString code;
    QString serverMessage;
    if (parseError.error == QJsonParseError::NoError && document.isObject()) {
        const QJsonObject object = document.object();
        code = object.value(QStringLiteral("code")).toString();
        serverMessage = object.value(QStringLiteral("message")).toString().trimmed();
    }
    if (codeOut) {
        *codeOut = code;
    }
    if (codeOut && code.isEmpty()) {
        *codeOut = httpStatus >= 500 ? QStringLiteral("INTERNAL")
                                     : QStringLiteral("HTTP_ERROR");
    }

    if (code == QStringLiteral("AUTH_INVALID")) {
        return QStringLiteral("Неверный логин или пароль.");
    }
    if (code == QStringLiteral("AUTH_EXPIRED")) {
        return QStringLiteral("Сессия истекла. Войдите снова.");
    }
    if (code == QStringLiteral("FORBIDDEN")) {
        return QStringLiteral("Недостаточно прав для этого действия.");
    }
    if (code == QStringLiteral("NOT_FOUND")) {
        return QStringLiteral("Запрошенный ресурс не найден на сервере.");
    }
    if (code == QStringLiteral("QUOTA_EXCEEDED")) {
        return QStringLiteral("Недостаточно места в хранилище.");
    }
    if (code == QStringLiteral("DISK_FULL")) {
        return QStringLiteral("На сервере закончилось место на диске.");
    }
    if (code == QStringLiteral("UPLOAD_INCOMPLETE")) {
        return QStringLiteral("Загрузка файла не завершена.");
    }
    if (code == QStringLiteral("CLEANUP_IN_PROGRESS")) {
        return QStringLiteral("Сервер выполняет очистку хранилища. Повторите позже.");
    }
    if (code == QStringLiteral("SNAPSHOT_REQUIRED")) {
        return QStringLiteral("Требуется полная синхронизация с сервером.");
    }
    if (code == QStringLiteral("RATE_LIMITED")) {
        return QStringLiteral("Слишком много запросов. Повторите позже.");
    }
    if (code == QStringLiteral("VERSION_UNSUPPORTED")) {
        return QStringLiteral("Версия клиента не поддерживается сервером.");
    }
    if (code == QStringLiteral("PASSWORD_CHANGE_REQUIRED")) {
        return QStringLiteral("Требуется смена пароля.");
    }
    if (code == QStringLiteral("PIN_LIMIT_REACHED")) {
        return QStringLiteral("Можно закрепить не более 20 чатов.");
    }
    if (code == QStringLiteral("IDEMPOTENCY_MISMATCH")) {
        return QStringLiteral("Сообщение с таким идентификатором уже существует.");
    }
    if (code == QStringLiteral("INTERNAL")) {
        return QStringLiteral("Внутренняя ошибка сервера.");
    }

    // Для VALIDATION/CONFLICT и неизвестных кодов сообщение сервера полезнее.
    if (!serverMessage.isEmpty()) {
        return serverMessage;
    }

    switch (httpStatus) {
    case 400:
        return QStringLiteral("Некорректный запрос.");
    case 401:
        return QStringLiteral("Требуется авторизация. Проверьте логин и пароль.");
    case 403:
        return QStringLiteral("Доступ запрещён.");
    case 404:
        return QStringLiteral("Сервер не найден по указанному адресу.");
    case 409:
        return QStringLiteral("Конфликт данных на сервере.");
    case 410:
        return QStringLiteral("Данные удалены или больше недоступны.");
    case 413:
        return QStringLiteral("Файл слишком большой.");
    case 422:
        return QStringLiteral("Сервер отклонил данные запроса.");
    case 426:
        return QStringLiteral("Версия клиента не поддерживается сервером.");
    case 429:
        return QStringLiteral("Слишком много запросов. Повторите позже.");
    case 503:
        return QStringLiteral("Сервер временно недоступен. Повторите позже.");
    case 507:
        return QStringLiteral("На сервере недостаточно места.");
    default:
        return QStringLiteral("Ошибка сервера (HTTP %1).").arg(httpStatus);
    }
}

QString ApiClient::networkErrorMessage(QNetworkReply::NetworkError error)
{
    switch (error) {
    case QNetworkReply::ConnectionRefusedError:
        return QStringLiteral(
            "Не удалось подключиться к серверу. Проверьте адрес и что сервер запущен.");
    case QNetworkReply::RemoteHostClosedError:
        return QStringLiteral("Сервер разорвал соединение.");
    case QNetworkReply::HostNotFoundError:
        return QStringLiteral("Адрес сервера не найден.");
    case QNetworkReply::TimeoutError:
    case QNetworkReply::OperationCanceledError:
        return QStringLiteral("Сервер не ответил вовремя (таймаут).");
    case QNetworkReply::SslHandshakeFailedError:
        return QStringLiteral(
            "Не удалось установить защищённое TLS-соединение. Проверьте сертификат сервера.");
    case QNetworkReply::TemporaryNetworkFailureError:
    case QNetworkReply::NetworkSessionFailedError:
        return QStringLiteral("Сеть недоступна. Проверьте подключение.");
    case QNetworkReply::ProtocolUnknownError:
    case QNetworkReply::ProtocolInvalidOperationError:
        return QStringLiteral("Неподдерживаемый протокол. Используйте http:// или https://.");
    default:
        return QStringLiteral("Не удалось выполнить сетевой запрос к серверу.");
    }
}
