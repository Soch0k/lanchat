#include "apiclient.h"

#include "rdpsettings.h"
#include "securestore.h"
#include "tlsconfig.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QSaveFile>
#include <QSslCertificate>
#include <QSslError>
#include <QSslSocket>
#include <QSysInfo>
#include <QTimer>
#include <QUrlQuery>
#include <QUuid>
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
    QJsonArray items = object.value(QStringLiteral("items")).toArray();
    if (items.isEmpty() && object.value(QStringLiteral("users")).isArray()) {
        // Текущий сервер отдаёт {"users":[...]}; старые/другие эндпоинты —
        // {"items":[...]}. Без fallback «Новый чат» всегда пустой.
        items = object.value(QStringLiteral("users")).toArray();
    }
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

QVector<AdminUser> parseAdminUsers(const QJsonObject &object)
{
    QVector<AdminUser> users;
    QJsonArray items = object.value(QStringLiteral("items")).toArray();
    if (items.isEmpty() && object.value(QStringLiteral("users")).isArray()) {
        // Текущий сервер: {"users":[...],"total":N,"limit":L,"offset":O}.
        items = object.value(QStringLiteral("users")).toArray();
    }
    users.reserve(items.size());
    for (const QJsonValue &value : items) {
        if (!value.isObject()) {
            continue;
        }
        const AdminUser user = AdminUser::fromJson(value.toObject());
        if (user.isValid()) {
            users.append(user);
        }
    }
    return users;
}

QVector<AdminSession> parseAdminSessions(const QJsonObject &object)
{
    QVector<AdminSession> sessions;
    const QJsonArray items = object.value(QStringLiteral("items")).toArray();
    sessions.reserve(items.size());
    for (const QJsonValue &value : items) {
        if (!value.isObject()) {
            continue;
        }
        const AdminSession session = AdminSession::fromJson(value.toObject());
        if (session.isValid()) {
            sessions.append(session);
        }
    }
    return sessions;
}

QVector<AuditEntry> parseAuditEntries(const QJsonObject &object)
{
    QVector<AuditEntry> entries;
    const QJsonArray items = object.value(QStringLiteral("items")).toArray();
    entries.reserve(items.size());
    for (const QJsonValue &value : items) {
        if (!value.isObject()) {
            continue;
        }
        const AuditEntry entry = AuditEntry::fromJson(value.toObject());
        if (entry.isValid()) {
            entries.append(entry);
        }
    }
    return entries;
}

QVector<SavedItem> parseSavedItems(const QJsonObject &object)
{
    QVector<SavedItem> items;
    const QJsonArray array = object.value(QStringLiteral("items")).toArray();
    items.reserve(array.size());
    for (const QJsonValue &value : array) {
        if (!value.isObject()) {
            continue;
        }
        const SavedItem item = SavedItem::fromJson(value.toObject());
        if (item.isValid()) {
            items.append(item);
        }
    }
    return items;
}

QVector<Task> parseTasks(const QJsonObject &object)
{
    QVector<Task> tasks;
    const QJsonArray array = object.value(QStringLiteral("items")).toArray();
    tasks.reserve(array.size());
    for (const QJsonValue &value : array) {
        if (!value.isObject()) {
            continue;
        }
        const Task task = Task::fromJson(value.toObject());
        if (task.isValid()) {
            tasks.append(task);
        }
    }
    return tasks;
}

QList<QPair<QByteArray, QByteArray>> headersFromVariant(const QVariant &value)
{
    QList<QPair<QByteArray, QByteArray>> headers;
    const QVariantList list = value.toList();
    for (const QVariant &entry : list) {
        const QVariantList pair = entry.toList();
        if (pair.size() == 2) {
            headers.append({pair.at(0).toByteArray(), pair.at(1).toByteArray()});
        }
    }
    return headers;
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
    , m_refreshTimer(new QTimer(this))
    , m_sslConfiguration(QSslConfiguration::defaultConfiguration())
{
    m_sslConfiguration.setPeerVerifyMode(QSslSocket::VerifyPeer);
    m_sslConfiguration.setProtocol(QSsl::TlsV1_2OrLater);

    m_refreshTimer->setSingleShot(true);
    connect(m_refreshTimer, &QTimer::timeout, this, &ApiClient::refreshSession);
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
    if (!m_baseUrl.isEmpty() && m_baseUrl != normalized) {
        // Сессия привязана к серверу: при смене адреса refresh-токен старого
        // сервера больше не используется и удаляется.
        clearSession();
        m_manager->clearConnectionCache();
    }
    m_baseUrl = normalized;
    return true;
}

bool ApiClient::setTlsOptions(const QString &caFile, const QString &fingerprint,
                              QString *errorMessage)
{
    QSslConfiguration configuration;
    QByteArray normalizedFingerprint;
    QString error;
    if (!TlsConfig::loadConfiguration(caFile, fingerprint, &configuration,
                                      &normalizedFingerprint, &error)) {
        if (errorMessage) {
            *errorMessage = error;
        }
        // Не сохраняем частично применённую конфигурацию с предыдущего запуска:
        // при ошибке работаем только с системными CA.
        m_sslConfiguration = QSslConfiguration::defaultConfiguration();
        m_sslConfiguration.setPeerVerifyMode(QSslSocket::VerifyPeer);
        m_sslConfiguration.setProtocol(QSsl::TlsV1_2OrLater);
        m_tlsFingerprint.clear();
        m_hasCustomCa = false;
        m_manager->clearConnectionCache();
        return false;
    }

    m_sslConfiguration = configuration;
    m_tlsFingerprint = normalizedFingerprint;
    m_hasCustomCa = !caFile.trimmed().isEmpty();
    m_manager->clearConnectionCache();
    if (errorMessage) {
        errorMessage->clear();
    }
    return true;
}

QSslConfiguration ApiClient::sslConfiguration() const
{
    return m_sslConfiguration;
}

QByteArray ApiClient::tlsFingerprint() const
{
    return m_tlsFingerprint;
}

QString ApiClient::normalizeFingerprint(const QString &fingerprint)
{
    return TlsConfig::normalizeFingerprint(fingerprint);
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

    if (request.url().scheme() == QStringLiteral("https")) {
        request.setSslConfiguration(m_sslConfiguration);
    }

    if (authenticated && !m_accessToken.isEmpty()) {
        request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());
    }
    return request;
}

QNetworkReply *ApiClient::sendRequest(
    const QString &method, const QString &path, const QByteArray &body,
    bool authenticated, const QString &operation, const QVariantMap &context,
    const QByteArray &contentType,
    const QList<QPair<QByteArray, QByteArray>> &extraHeaders)
{
    QNetworkRequest request = buildRequest(path, authenticated);
    if (!contentType.isEmpty()) {
        request.setHeader(QNetworkRequest::ContentTypeHeader,
                          QString::fromLatin1(contentType));
    }
    for (const auto &header : extraHeaders) {
        request.setRawHeader(header.first, header.second);
    }
    const QString normalizedMethod = method.toUpper();

    QNetworkReply *reply = nullptr;
    if (normalizedMethod == QStringLiteral("GET")) {
        reply = m_manager->get(request);
    } else if (normalizedMethod == QStringLiteral("POST")) {
        reply = m_manager->post(request, body);
    } else if (normalizedMethod == QStringLiteral("DELETE")) {
        reply = m_manager->deleteResource(request);
    } else {
        reply = m_manager->sendCustomRequest(request, normalizedMethod.toUtf8(),
                                             body);
    }
    if (!reply) {
        // QNetworkAccessManager не возвращает nullptr в штатном режиме; на
        // всякий случай не оставляем вызывающий код без ответа.
        emit requestFailedDetailed(operation,
                                   QStringLiteral("Не удалось создать сетевой запрос."),
                                   QStringLiteral("INTERNAL"), 0);
        emit requestFailed(operation,
                           QStringLiteral("Не удалось создать сетевой запрос."));
        return nullptr;
    }

    reply->setProperty("operation", operation);
    reply->setProperty("lc_method", normalizedMethod);
    reply->setProperty("lc_path", path);
    reply->setProperty("lc_body", body);
    reply->setProperty("lc_authenticated", authenticated);
    reply->setProperty("lc_retried", false);
    reply->setProperty("lc_access_token",
                       authenticated ? m_accessToken : QString());
    reply->setProperty("lc_context", context);
    reply->setProperty("lc_content_type", contentType);
    QVariantList headerVariants;
    for (const auto &header : extraHeaders) {
        headerVariants.append(QVariantList{header.first, header.second});
    }
    reply->setProperty("lc_extra_headers", headerVariants);
    for (auto it = context.cbegin(); it != context.cend(); ++it) {
        reply->setProperty(it.key().toUtf8().constData(), it.value());
    }

    if (request.url().scheme() == QStringLiteral("https")) {
        // encrypted() приходит после TLS-handshake, но до чтения ответа.
        // При несовпадении fingerprint обрываем запрос как можно раньше,
        // чтобы не отправить Authorization/пароль на чужой сертификат.
        connect(reply, &QNetworkReply::encrypted, this, [this, reply]() {
            if (m_tlsFingerprint.isEmpty()) {
                return;
            }
            QString fingerprintError;
            if (TlsConfig::verifyPeerFingerprint(
                    reply->sslConfiguration(), m_tlsFingerprint,
                    &fingerprintError)) {
                return;
            }

            // CA-проверка уже прошла (иначе sslErrors выставил бы
            // lc_tls_error и handshake не дошёл бы до encrypted). При смене
            // leaf сертификата сервером сохраняем новый pin вместо разрыва
            // соединения; CA остаётся доверенным корнем.
            if (m_hasCustomCa
                && reply->property("lc_tls_error").toString().isEmpty()) {
                const QString actual = TlsConfig::certificateFingerprint(
                    reply->sslConfiguration().peerCertificate());
                if (!actual.isEmpty()) {
                    m_tlsFingerprint = actual.toLatin1();
                    emit tlsFingerprintRotated(actual);
                    return;
                }
            }

            reply->setProperty("lc_tls_error", fingerprintError);
            reply->abort();
        });
        connect(reply, &QNetworkReply::sslErrors, this,
                [this, reply](const QList<QSslError> &errors) {
                    // Проверка TLS не отключается: ignoreSslErrors() не
                    // вызывается. Сохраняем детали для понятной ошибки.
                    reply->setProperty(
                        "lc_tls_error",
                        TlsConfig::describeSslErrors(errors, m_tlsFingerprint));
                });
    }

    connect(reply, &QNetworkReply::finished, this, [this, reply, operation]() {
        handleReply(reply, operation);
    });
    return reply;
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

    sendRequest(QStringLiteral("GET"), apiPath(QStringLiteral("/health")),
                QByteArray(), false, QStringLiteral("health"));
}

void ApiClient::checkForUpdate()
{
    if (m_baseUrl.isEmpty()) {
        return;
    }

#if defined(Q_OS_WIN)
    const QString platform = QStringLiteral("windows10");
#elif defined(Q_OS_LINUX)
    const QString platform = QStringLiteral("linux");
#else
    const QString platform = QStringLiteral("linux");
#endif

    QString appVersion = QCoreApplication::applicationVersion().trimmed();
    if (appVersion.isEmpty()) {
        appVersion = QStringLiteral("0.0.0");
    }
    const QString path = apiPath(QStringLiteral("/client/update"))
        + queryParameters({
              {QStringLiteral("platform"), platform},
              {QStringLiteral("version"), appVersion},
          });
    sendRequest(QStringLiteral("GET"), path, QByteArray(), false,
                QStringLiteral("checkForUpdate"));
}

void ApiClient::login(const QString &username, const QString &password)
{
    if (m_baseUrl.isEmpty()) {
        emit requestFailed(QStringLiteral("login"),
                           QStringLiteral("Адрес сервера не задан."));
        return;
    }

    // Новый вход заменяет сохранённую сессию (в том числе другого пользователя).
    clearSession();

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

    sendRequest(QStringLiteral("POST"), apiPath(QStringLiteral("/auth/login")),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), false,
                QStringLiteral("login"));
}

void ApiClient::changePassword(const QString &currentPassword,
                               const QString &newPassword)
{
    if (!ensureSession(QStringLiteral("changePassword"))) {
        return;
    }
    if (currentPassword.isEmpty()) {
        emit requestFailedDetailed(QStringLiteral("changePassword"),
                                   QStringLiteral("Введите текущий пароль."),
                                   QStringLiteral("VALIDATION"), 0);
        return;
    }
    if (newPassword.size() < 10) {
        emit requestFailedDetailed(
            QStringLiteral("changePassword"),
            QStringLiteral("Новый пароль должен содержать не менее 10 символов."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("current_password"), currentPassword);
    payload.insert(QStringLiteral("new_password"), newPassword);
    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/me/password")),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("changePassword"));
}

void ApiClient::fetchMe()
{
    if (!ensureSession(QStringLiteral("me"))) {
        return;
    }

    sendRequest(QStringLiteral("GET"), apiPath(QStringLiteral("/me")),
                QByteArray(), true, QStringLiteral("me"));
}

void ApiClient::updateRdpProfile(const QString &rdpHost, int rdpPort,
                                 bool rdpEnabled, const QString &hostname)
{
    if (!ensureSession(QStringLiteral("updateRdpProfile"))) {
        return;
    }

    RdpSettings::Profile profile;
    profile.host = rdpHost.trimmed();
    profile.port = rdpPort;
    profile.enabled = rdpEnabled;
    profile.hostname = hostname.trimmed();

    QString error;
    if (!RdpSettings::validateProfile(profile, &error)) {
        emit requestFailedDetailed(QStringLiteral("updateRdpProfile"), error,
                                   QStringLiteral("VALIDATION"), 0);
        emit requestFailed(QStringLiteral("updateRdpProfile"), error);
        return;
    }

    QJsonObject payload;
    // Пустая строка (а не null) очищает ранее сохранённый host на сервере.
    payload.insert(QStringLiteral("rdp_host"), profile.host);
    payload.insert(QStringLiteral("rdp_port"), profile.port);
    payload.insert(QStringLiteral("rdp_enabled"), profile.enabled);
    payload.insert(QStringLiteral("hostname"), profile.hostname);

    sendRequest(QStringLiteral("PATCH"), apiPath(QStringLiteral("/me")),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("updateRdpProfile"));
}

void ApiClient::logout()
{
    if (m_accessToken.isEmpty() && m_refreshToken.isEmpty()) {
        clearSession();
        emit logoutSucceeded();
        return;
    }

    QJsonObject payload;
    if (!m_refreshToken.isEmpty()) {
        payload.insert(QStringLiteral("refresh_token"), m_refreshToken);
    }

    // Запрос строится до clearSession(), чтобы Authorization и refresh_token
    // ушли на сервер; локальная сессия завершается сразу.
    sendRequest(QStringLiteral("POST"), apiPath(QStringLiteral("/auth/logout")),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("logout"));
    clearSession();
}

void ApiClient::refreshSession()
{
    if (m_refreshing) {
        // Single-flight: параллельные 401 ждут результат одного refresh.
        return;
    }
    if (m_baseUrl.isEmpty()) {
        emit refreshFailed(QStringLiteral("Адрес сервера не задан."), false);
        return;
    }
    if (m_refreshToken.isEmpty()) {
        clearSession();
        const QString message =
            QStringLiteral("Сессия истекла. Войдите снова.");
        emit refreshFailed(message, true);
        emit unauthorized(QStringLiteral("refresh"));
        return;
    }

    m_refreshing = true;

    QJsonObject payload;
    payload.insert(QStringLiteral("refresh_token"), m_refreshToken);
    QNetworkReply *reply = sendRequest(
        QStringLiteral("POST"), apiPath(QStringLiteral("/auth/refresh")),
        QJsonDocument(payload).toJson(QJsonDocument::Compact), false,
        QStringLiteral("refresh"));
    if (!reply) {
        m_refreshing = false;
        finishRefreshFailure(
            QStringLiteral("Не удалось создать запрос обновления сессии."),
            false);
        return;
    }
    m_refreshReply = reply;
}

bool ApiClient::hasRefreshToken() const
{
    return !m_refreshToken.isEmpty();
}

void ApiClient::setRestoredSession(const QString &refreshToken,
                                   const QString &userId,
                                   const QString &username)
{
    m_refreshTimer->stop();
    m_pendingRequests.clear();
    m_uploadTotals.clear();
    m_refreshing = false;
    m_accessToken.clear();
    m_refreshToken = refreshToken;
    m_userId = userId;
    m_username = username;
    m_accessExpiresAtMs = 0;
    m_mustChangePassword = false;
}

void ApiClient::startPairing()
{
    if (!ensureSession(QStringLiteral("startPairing"))) {
        return;
    }

    QString deviceName = QSysInfo::machineHostName().trimmed();
    if (deviceName.isEmpty()) {
        deviceName = QStringLiteral("desktop");
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("device_name"), deviceName);
    payload.insert(QStringLiteral("ttl_seconds"), 600);
    // Поле не обязательно по OpenAPI, но сервер использует его для QR-payload,
    // чтобы Android подключился к тому же адресу, что и desktop.
    payload.insert(QStringLiteral("server_url"), m_baseUrl);

    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/auth/pairing/start")),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("startPairing"));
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
    sendRequest(QStringLiteral("GET"), path, QByteArray(), true,
                QStringLiteral("listChats"));
}

void ApiClient::createDirectChat(const QString &userId)
{
    if (!ensureSession(QStringLiteral("createDirectChat"))) {
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("type"), QStringLiteral("direct"));
    payload.insert(QStringLiteral("member_ids"), QJsonArray{userId});

    sendRequest(QStringLiteral("POST"), apiPath(QStringLiteral("/chats")),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("createDirectChat"),
                {{QStringLiteral("userId"), userId}});
}

void ApiClient::createGroupChat(const QString &title,
                                const QStringList &memberIds)
{
    if (!ensureSession(QStringLiteral("createGroupChat"))) {
        return;
    }
    const QString normalizedTitle = title.trimmed();
    if (normalizedTitle.isEmpty() || memberIds.isEmpty()) {
        emit requestFailedDetailed(
            QStringLiteral("createGroupChat"),
            QStringLiteral("Нужны название группы и хотя бы один участник."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }

    QJsonArray members;
    for (const QString &memberId : memberIds) {
        if (!memberId.trimmed().isEmpty()) {
            members.append(memberId.trimmed());
        }
    }
    if (members.isEmpty()) {
        emit requestFailedDetailed(
            QStringLiteral("createGroupChat"),
            QStringLiteral("Не выбраны участники группы."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("type"), QStringLiteral("group"));
    payload.insert(QStringLiteral("title"), normalizedTitle);
    payload.insert(QStringLiteral("member_ids"), members);

    sendRequest(QStringLiteral("POST"), apiPath(QStringLiteral("/chats")),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("createGroupChat"));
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
    sendRequest(QStringLiteral("GET"), path, QByteArray(), true,
                QStringLiteral("listMessages"),
                {{QStringLiteral("chatId"), chatId},
                 {QStringLiteral("beforeId"), beforeId}});
}

void ApiClient::sendMessage(const QString &chatId, const QString &text,
                            const QString &clientMsgId,
                            const QString &replyToId,
                            const QStringList &attachmentIds)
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
    if (!text.isEmpty()) {
        payload.insert(QStringLiteral("text"), text);
    }
    if (!replyToId.isEmpty()) {
        payload.insert(QStringLiteral("reply_to_id"), replyToId);
    }
    if (!attachmentIds.isEmpty()) {
        QStringList uniqueIds;
        for (const QString &id : attachmentIds) {
            if (!id.isEmpty() && !uniqueIds.contains(id)) {
                uniqueIds.append(id);
            }
        }
        QJsonArray array;
        for (const QString &id : uniqueIds.mid(0, 10)) {
            array.append(id);
        }
        if (!array.isEmpty()) {
            payload.insert(QStringLiteral("attachment_ids"), array);
        }
    }

    sendRequest(
        QStringLiteral("POST"),
        apiPath(QStringLiteral("/chats/%1/messages").arg(chatId)),
        QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
        QStringLiteral("sendMessage"),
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

    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/chats/%1/read").arg(chatId)),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("markRead"),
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

    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/chats/%1/pin").arg(chatId)),
                QByteArray(), true, QStringLiteral("pinChat"),
                {{QStringLiteral("chatId"), chatId}});
}

void ApiClient::unpinChat(const QString &chatId)
{
    if (!ensureSession(QStringLiteral("unpinChat"))) {
        return;
    }
    if (chatId.isEmpty()) {
        return;
    }

    sendRequest(QStringLiteral("DELETE"),
                apiPath(QStringLiteral("/chats/%1/pin").arg(chatId)),
                QByteArray(), true, QStringLiteral("unpinChat"),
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
    sendRequest(QStringLiteral("GET"), path, QByteArray(), true,
                QStringLiteral("sync"),
                {{QStringLiteral("sinceSeq"), sinceSeq}});
}

void ApiClient::getUsers(const QString &query, int limit)
{
    if (!ensureSession(QStringLiteral("getUsers"))) {
        return;
    }

    const int safeLimit = qBound(1, limit, 500);
    const QString path = apiPath(QStringLiteral("/users"))
        + queryParameters({
              {QStringLiteral("query"), query},
              {QStringLiteral("limit"), QString::number(safeLimit)},
          });
    sendRequest(QStringLiteral("GET"), path, QByteArray(), true,
                QStringLiteral("getUsers"));
}

void ApiClient::startUpload(const QString &filename, qint64 size,
                            const QString &sha256, const QString &mime,
                            const QString &localId)
{
    const QString operationId = localId.isEmpty()
        ? QUuid::createUuid().toString(QUuid::WithoutBraces)
        : localId;
    if (!ensureSession(QStringLiteral("startUpload"))) {
        emit uploadFailed(operationId, QString(),
                          QStringLiteral("Нет активной сессии. Войдите заново."),
                          QStringLiteral("AUTH_EXPIRED"), false);
        return;
    }
    if (filename.trimmed().isEmpty() || size <= 0 || sha256.size() != 64) {
        const QString message =
            QStringLiteral("Некорректные параметры загрузки файла.");
        emit uploadFailed(operationId, QString(), message,
                          QStringLiteral("VALIDATION"), false);
        emit requestFailedDetailed(QStringLiteral("startUpload"), message,
                                   QStringLiteral("VALIDATION"), 0);
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("filename"), filename);
    payload.insert(QStringLiteral("size"), static_cast<double>(size));
    payload.insert(QStringLiteral("sha256"), sha256.toLower());
    payload.insert(QStringLiteral("mime"),
                   mime.isEmpty() ? QStringLiteral("application/octet-stream")
                                  : mime);

    sendRequest(
        QStringLiteral("POST"), apiPath(QStringLiteral("/uploads")),
        QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
        QStringLiteral("startUpload"),
        {{QStringLiteral("localId"), operationId},
         {QStringLiteral("filename"), filename},
         {QStringLiteral("size"), size}},
        QByteArray(),
        {{"Idempotency-Key", operationId.toUtf8()},
         {"X-Client-Version",
          QCoreApplication::applicationVersion().toUtf8()}});
}

void ApiClient::uploadChunk(const QString &localId, const QString &uploadId,
                            qint64 offset, const QByteArray &data,
                            qint64 totalSize)
{
    if (!ensureSession(QStringLiteral("uploadChunk"))) {
        emit uploadFailed(localId, uploadId,
                          QStringLiteral("Нет активной сессии. Войдите заново."),
                          QStringLiteral("AUTH_EXPIRED"), false);
        return;
    }
    if (uploadId.isEmpty() || offset < 0 || data.isEmpty() || totalSize <= 0
        || offset + data.size() > totalSize) {
        const QString message =
            QStringLiteral("Некорректный чанк загрузки файла.");
        emit uploadFailed(localId, uploadId, message,
                          QStringLiteral("VALIDATION"), false);
        return;
    }

    const qint64 end = offset + data.size() - 1;
    const QByteArray contentRange = QStringLiteral("bytes %1-%2/%3")
                                        .arg(offset)
                                        .arg(end)
                                        .arg(totalSize)
                                        .toUtf8();
    sendRequest(
        QStringLiteral("PUT"),
        apiPath(QStringLiteral("/uploads/%1").arg(uploadId)), data, true,
        QStringLiteral("uploadChunk"),
        {{QStringLiteral("localId"), localId},
         {QStringLiteral("uploadId"), uploadId},
         {QStringLiteral("offset"), offset},
         {QStringLiteral("chunkBytes"), data.size()},
         {QStringLiteral("totalSize"), totalSize}},
        "application/octet-stream",
        {{"Content-Range", contentRange}});
}

void ApiClient::uploadChunk(const QString &uploadId, qint64 offset,
                            const QByteArray &data)
{
    const auto it = m_uploadTotals.constFind(uploadId);
    if (it == m_uploadTotals.cend()) {
        emit uploadFailed(QString(), uploadId,
                          QStringLiteral("Сессия загрузки не найдена. "
                                         "Начните загрузку заново."),
                          QStringLiteral("VALIDATION"), false);
        return;
    }
    uploadChunk(it.value().first, uploadId, offset, data, it.value().second);
}

void ApiClient::completeUpload(const QString &localId, const QString &uploadId,
                               const QString &sha256)
{
    if (!ensureSession(QStringLiteral("completeUpload"))) {
        emit uploadFailed(localId, uploadId,
                          QStringLiteral("Нет активной сессии. Войдите заново."),
                          QStringLiteral("AUTH_EXPIRED"), false);
        return;
    }
    if (uploadId.isEmpty()) {
        emit uploadFailed(localId, uploadId,
                          QStringLiteral("Сессия загрузки не создана."),
                          QStringLiteral("VALIDATION"), false);
        return;
    }

    QJsonObject payload;
    if (sha256.size() == 64) {
        payload.insert(QStringLiteral("sha256"), sha256.toLower());
    }

    sendRequest(
        QStringLiteral("POST"),
        apiPath(QStringLiteral("/uploads/%1/complete").arg(uploadId)),
        QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
        QStringLiteral("completeUpload"),
        {{QStringLiteral("localId"), localId},
         {QStringLiteral("uploadId"), uploadId}},
        QByteArray(),
        {{"Idempotency-Key",
          QStringLiteral("complete-%1").arg(uploadId).toUtf8()}});
}

void ApiClient::completeUpload(const QString &uploadId)
{
    const auto it = m_uploadTotals.constFind(uploadId);
    completeUpload(it == m_uploadTotals.cend() ? QString() : it.value().first,
                   uploadId);
}

void ApiClient::cancelUpload(const QString &localId, const QString &uploadId)
{
    if (uploadId.isEmpty()) {
        emit uploadCanceled(localId, uploadId);
        return;
    }
    if (!ensureSession(QStringLiteral("cancelUpload"))) {
        emit uploadCanceled(localId, uploadId);
        return;
    }

    sendRequest(QStringLiteral("DELETE"),
                apiPath(QStringLiteral("/uploads/%1").arg(uploadId)),
                QByteArray(), true, QStringLiteral("cancelUpload"),
                {{QStringLiteral("localId"), localId},
                 {QStringLiteral("uploadId"), uploadId}});
}

void ApiClient::cancelUpload(const QString &uploadId)
{
    const auto it = m_uploadTotals.constFind(uploadId);
    cancelUpload(it == m_uploadTotals.cend() ? QString() : it.value().first,
                 uploadId);
}

void ApiClient::downloadFile(const QString &attachmentId,
                             const QString &destinationPath,
                             const QString &localId)
{
    const QString operationId = localId.isEmpty()
        ? QUuid::createUuid().toString(QUuid::WithoutBraces)
        : localId;
    if (!ensureSession(QStringLiteral("downloadFile"))) {
        emit downloadFailed(operationId, attachmentId,
                            QStringLiteral("Нет активной сессии. Войдите заново."),
                            QStringLiteral("AUTH_EXPIRED"));
        return;
    }
    if (attachmentId.isEmpty() || destinationPath.isEmpty()) {
        emit downloadFailed(operationId, attachmentId,
                            QStringLiteral("Не указан файл или путь сохранения."),
                            QStringLiteral("VALIDATION"));
        return;
    }

    const QFileInfo destinationInfo(destinationPath);
    if (!QDir().mkpath(destinationInfo.absolutePath())) {
        emit downloadFailed(
            operationId, attachmentId,
            QStringLiteral("Не удалось создать каталог для сохранения файла."),
            QStringLiteral("FILESYSTEM"));
        return;
    }

    QNetworkRequest request =
        buildRequest(apiPath(QStringLiteral("/files/%1").arg(attachmentId)),
                     true);
    request.setRawHeader("Accept", "application/octet-stream");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply *reply = m_manager->get(request);
    if (!reply) {
        emit downloadFailed(operationId, attachmentId,
                            QStringLiteral("Не удалось создать запрос скачивания."),
                            QStringLiteral("INTERNAL"));
        return;
    }

    reply->setProperty("lc_local_id", operationId);
    reply->setProperty("lc_attachment_id", attachmentId);
    reply->setProperty("lc_destination", destinationPath);
    reply->setProperty("lc_canceled", false);
    m_downloads.insert(operationId, reply);

    if (request.url().scheme() == QStringLiteral("https")) {
        connect(reply, &QNetworkReply::encrypted, this, [this, reply]() {
            if (m_tlsFingerprint.isEmpty()) {
                return;
            }
            QString fingerprintError;
            if (TlsConfig::verifyPeerFingerprint(
                    reply->sslConfiguration(), m_tlsFingerprint,
                    &fingerprintError)) {
                return;
            }

            // CA-проверка уже прошла (иначе sslErrors выставил бы
            // lc_tls_error и handshake не дошёл бы до encrypted). При смене
            // leaf сертификата сервером сохраняем новый pin вместо разрыва
            // соединения; CA остаётся доверенным корнем.
            if (m_hasCustomCa
                && reply->property("lc_tls_error").toString().isEmpty()) {
                const QString actual = TlsConfig::certificateFingerprint(
                    reply->sslConfiguration().peerCertificate());
                if (!actual.isEmpty()) {
                    m_tlsFingerprint = actual.toLatin1();
                    emit tlsFingerprintRotated(actual);
                    return;
                }
            }

            reply->setProperty("lc_tls_error", fingerprintError);
            reply->abort();
        });
        connect(reply, &QNetworkReply::sslErrors, this,
                [this, reply](const QList<QSslError> &errors) {
                    reply->setProperty(
                        "lc_tls_error",
                        TlsConfig::describeSslErrors(errors, m_tlsFingerprint));
                });
    }

    auto *file = new QSaveFile(destinationPath, reply);
    if (!file->open(QIODevice::WriteOnly)) {
        const QString message =
            QStringLiteral("Не удалось открыть файл для записи: %1")
                .arg(file->errorString());
        m_downloads.remove(operationId);
        reply->abort();
        reply->deleteLater();
        emit downloadFailed(operationId, attachmentId, message,
                            QStringLiteral("FILESYSTEM"));
        return;
    }

    connect(reply, &QNetworkReply::readyRead, this, [this, reply, file,
                                                     operationId, attachmentId]() {
        const QByteArray data = reply->readAll();
        if (data.isEmpty()) {
            return;
        }
        if (file->write(data) != data.size()) {
            reply->setProperty("lc_write_error", file->errorString());
            reply->abort();
            return;
        }
        const qint64 received = file->size();
        const qint64 total = reply->header(QNetworkRequest::ContentLengthHeader)
                                 .toLongLong();
        emit downloadProgress(operationId, attachmentId, received, total);
    });

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, file, operationId, attachmentId]() {
                m_downloads.remove(operationId);
                reply->deleteLater();

                const bool canceled =
                    reply->property("lc_canceled").toBool();
                if (canceled) {
                    file->cancelWriting();
                    file->deleteLater();
                    emit downloadCanceled(operationId, attachmentId);
                    return;
                }

                const QString tlsError = reply->property("lc_tls_error").toString();
                if (!tlsError.isEmpty()) {
                    file->cancelWriting();
                    file->deleteLater();
                    emit downloadFailed(operationId, attachmentId, tlsError,
                                        QStringLiteral("TLS"));
                    return;
                }

                const int httpStatus =
                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute)
                        .toInt();
                if (httpStatus >= 400) {
                    const QByteArray body = reply->readAll();
                    QString code;
                    const QString message =
                        serverErrorMessage(httpStatus, body, &code);
                    file->cancelWriting();
                    file->deleteLater();
                    emit downloadFailed(operationId, attachmentId, message, code);
                    return;
                }
                if (reply->error() != QNetworkReply::NoError) {
                    const QString message =
                        reply->property("lc_write_error").toString().isEmpty()
                        ? networkErrorMessage(reply->error())
                        : QStringLiteral("Ошибка записи файла: %1")
                              .arg(reply->property("lc_write_error").toString());
                    file->cancelWriting();
                    file->deleteLater();
                    emit downloadFailed(operationId, attachmentId, message,
                                        QStringLiteral("NETWORK"));
                    return;
                }

                const QByteArray tail = reply->readAll();
                if (!tail.isEmpty()) {
                    file->write(tail);
                }
                if (!file->commit()) {
                    emit downloadFailed(
                        operationId, attachmentId,
                        QStringLiteral("Не удалось сохранить файл: %1")
                            .arg(file->errorString()),
                        QStringLiteral("FILESYSTEM"));
                    file->deleteLater();
                    return;
                }
                file->deleteLater();
                emit downloadFinished(operationId, attachmentId,
                                      reply->property("lc_destination").toString());
            });
}

void ApiClient::cancelDownload(const QString &localId)
{
    const QPointer<QNetworkReply> reply = m_downloads.value(localId);
    if (!reply) {
        return;
    }
    reply->setProperty("lc_canceled", true);
    reply->abort();
}

void ApiClient::fetchThumbnail(const QString &attachmentId,
                               const QString &localId)
{
    const QString operationId = localId.isEmpty()
        ? QUuid::createUuid().toString(QUuid::WithoutBraces)
        : localId;
    if (!ensureSession(QStringLiteral("thumbnail"))) {
        emit thumbnailFailed(operationId, attachmentId,
                             QStringLiteral("Нет активной сессии."));
        return;
    }
    if (attachmentId.isEmpty()) {
        emit thumbnailFailed(operationId, attachmentId,
                             QStringLiteral("Не указан файл."));
        return;
    }

    QNetworkRequest request = buildRequest(
        apiPath(QStringLiteral("/files/%1/thumbnail").arg(attachmentId)), true);
    request.setRawHeader(
        "Accept", "image/png,image/jpeg,image/webp,image/gif,image/bmp");
    QNetworkReply *reply = m_manager->get(request);
    if (!reply) {
        emit thumbnailFailed(operationId, attachmentId,
                             QStringLiteral("Не удалось запросить превью."));
        return;
    }
    reply->setProperty("lc_local_id", operationId);
    reply->setProperty("lc_attachment_id", attachmentId);

    if (request.url().scheme() == QStringLiteral("https")) {
        connect(reply, &QNetworkReply::encrypted, this, [this, reply]() {
            if (m_tlsFingerprint.isEmpty()) {
                return;
            }
            QString fingerprintError;
            if (TlsConfig::verifyPeerFingerprint(
                    reply->sslConfiguration(), m_tlsFingerprint,
                    &fingerprintError)) {
                return;
            }

            // CA-проверка уже прошла (иначе sslErrors выставил бы
            // lc_tls_error и handshake не дошёл бы до encrypted). При смене
            // leaf сертификата сервером сохраняем новый pin вместо разрыва
            // соединения; CA остаётся доверенным корнем.
            if (m_hasCustomCa
                && reply->property("lc_tls_error").toString().isEmpty()) {
                const QString actual = TlsConfig::certificateFingerprint(
                    reply->sslConfiguration().peerCertificate());
                if (!actual.isEmpty()) {
                    m_tlsFingerprint = actual.toLatin1();
                    emit tlsFingerprintRotated(actual);
                    return;
                }
            }

            reply->setProperty("lc_tls_error", fingerprintError);
            reply->abort();
        });
        connect(reply, &QNetworkReply::sslErrors, this,
                [this, reply](const QList<QSslError> &errors) {
                    reply->setProperty(
                        "lc_tls_error",
                        TlsConfig::describeSslErrors(errors, m_tlsFingerprint));
                });
    }

    connect(reply, &QNetworkReply::finished, this, [this, reply,
                                                    operationId, attachmentId]() {
        reply->deleteLater();
        const int httpStatus =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();

        const QString tlsError = reply->property("lc_tls_error").toString();
        if (!tlsError.isEmpty()) {
            emit thumbnailFailed(operationId, attachmentId, tlsError);
            return;
        }
        if (httpStatus >= 400) {
            QString code;
            emit thumbnailFailed(operationId, attachmentId,
                                 serverErrorMessage(httpStatus, body, &code));
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            emit thumbnailFailed(operationId, attachmentId,
                                 networkErrorMessage(reply->error()));
            return;
        }
        if (body.isEmpty()) {
            emit thumbnailFailed(operationId, attachmentId,
                                 QStringLiteral("Превью отсутствует."));
            return;
        }
        constexpr int kMaxThumbnailBytes = 8 * 1024 * 1024;
        if (body.size() > kMaxThumbnailBytes) {
            emit thumbnailFailed(operationId, attachmentId,
                                 QStringLiteral("Превью слишком большое."));
            return;
        }

        const QString mime =
            reply->header(QNetworkRequest::ContentTypeHeader)
                .toString()
                .section(QLatin1Char(';'), 0, 0)
                .trimmed()
                .toLower();
        const QByteArray head = body.left(256).trimmed().toLower();
        if (mime.contains(QStringLiteral("svg"))
            || mime.contains(QStringLiteral("html"))
            || head.startsWith('<')) {
            emit thumbnailFailed(operationId, attachmentId,
                                 QStringLiteral("Небезопасный тип превью."));
            return;
        }
        if (!mime.startsWith(QStringLiteral("image/"))) {
            emit thumbnailFailed(operationId, attachmentId,
                                 QStringLiteral("Сервер вернул не изображение."));
            return;
        }
        emit thumbnailFetched(operationId, attachmentId, body, mime);
    });
}

void ApiClient::saveMessage(const QString &messageId,
                            const QStringList &attachmentIds)
{
    if (!ensureSession(QStringLiteral("saveMessage"))) {
        return;
    }
    if (messageId.isEmpty()) {
        emit requestFailed(QStringLiteral("saveMessage"),
                           QStringLiteral("Не указано сообщение."));
        return;
    }

    QJsonObject payload;
    if (!attachmentIds.isEmpty()) {
        QJsonArray array;
        for (const QString &id : attachmentIds.mid(0, 10)) {
            if (!id.isEmpty()) {
                array.append(id);
            }
        }
        payload.insert(QStringLiteral("attachment_ids"), array);
    }

    sendRequest(
        QStringLiteral("POST"),
        apiPath(QStringLiteral("/messages/%1/save").arg(messageId)),
        QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
        QStringLiteral("saveMessage"),
        {{QStringLiteral("messageId"), messageId}},
        QByteArray(),
        {{"Idempotency-Key",
          QStringLiteral("save-%1-%2")
              .arg(messageId, QUuid::createUuid().toString(QUuid::WithoutBraces))
              .toUtf8()}});
}

void ApiClient::saveFile(const QString &attachmentId)
{
    if (!ensureSession(QStringLiteral("saveFile"))) {
        return;
    }
    if (attachmentId.isEmpty()) {
        emit requestFailed(QStringLiteral("saveFile"),
                           QStringLiteral("Не указан файл."));
        return;
    }

    sendRequest(
        QStringLiteral("POST"),
        apiPath(QStringLiteral("/files/%1/save").arg(attachmentId)),
        QByteArray(), true, QStringLiteral("saveFile"),
        {{QStringLiteral("attachmentId"), attachmentId}}, QByteArray(),
        {{"Idempotency-Key",
          QStringLiteral("save-file-%1-%2")
              .arg(attachmentId,
                   QUuid::createUuid().toString(QUuid::WithoutBraces))
              .toUtf8()}});
}

void ApiClient::unsave(const QString &savedId)
{
    if (!ensureSession(QStringLiteral("unsave"))) {
        return;
    }
    if (savedId.isEmpty()) {
        return;
    }

    sendRequest(QStringLiteral("DELETE"),
                apiPath(QStringLiteral("/saved/%1").arg(savedId)),
                QByteArray(), true, QStringLiteral("unsave"),
                {{QStringLiteral("savedId"), savedId}});
}

void ApiClient::listSaved(int limit, const QString &cursor)
{
    if (!ensureSession(QStringLiteral("listSaved"))) {
        return;
    }

    const int safeLimit = qBound(1, limit, 100);
    const QString path = apiPath(QStringLiteral("/saved"))
        + queryParameters({
              {QStringLiteral("limit"), QString::number(safeLimit)},
              {QStringLiteral("cursor"), cursor},
          });
    sendRequest(QStringLiteral("GET"), path, QByteArray(), true,
                QStringLiteral("listSaved"));
}

void ApiClient::listTasks(const QString &role, const QString &status,
                          const QString &priority, bool overdueOnly,
                          const QString &cursor, int limit)
{
    if (!ensureSession(QStringLiteral("listTasks"))) {
        return;
    }

    QString normalizedRole = role;
    if (normalizedRole != QStringLiteral("creator")
        && normalizedRole != QStringLiteral("all")) {
        normalizedRole = QStringLiteral("assignee");
    }
    const int safeLimit = qBound(1, limit, 100);
    const QString path = apiPath(QStringLiteral("/tasks"))
        + queryParameters({
              {QStringLiteral("role"), normalizedRole},
              {QStringLiteral("status"), status},
              {QStringLiteral("priority"), priority},
              {QStringLiteral("overdue"),
               overdueOnly ? QStringLiteral("true") : QString()},
              {QStringLiteral("limit"), QString::number(safeLimit)},
              {QStringLiteral("cursor"), cursor},
          });
    sendRequest(QStringLiteral("GET"), path, QByteArray(), true,
                QStringLiteral("listTasks"),
                {{QStringLiteral("role"), normalizedRole},
                 {QStringLiteral("cursor"), cursor}});
}

void ApiClient::createTask(const QString &chatId,
                           const QString &sourceMessageId,
                           const QString &assigneeId, const QString &title,
                           const QString &description, const QString &priority,
                           const QString &dueDate, const QString &requestId,
                           const QStringList &attachmentIds)
{
    if (!ensureSession(QStringLiteral("createTask"))) {
        emit requestFailedDetailed(
            QStringLiteral("createTask"),
            QStringLiteral("Нет активной сессии. Войдите заново."),
            QStringLiteral("UNAUTHORIZED"), 401);
        return;
    }
    if (chatId.isEmpty() || assigneeId.isEmpty() || title.trimmed().isEmpty()) {
        emit requestFailedDetailed(
            QStringLiteral("createTask"),
            QStringLiteral("Не заполнены обязательные поля задания."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("chat_id"), chatId);
    if (!sourceMessageId.isEmpty()) {
        payload.insert(QStringLiteral("source_message_id"), sourceMessageId);
    }
    payload.insert(QStringLiteral("assignee_id"), assigneeId);
    payload.insert(QStringLiteral("title"), title.trimmed());
    payload.insert(QStringLiteral("description"), description);
    payload.insert(QStringLiteral("priority"), priority);
    if (!dueDate.isEmpty()) {
        payload.insert(QStringLiteral("due_date"), dueDate);
    }
    if (!attachmentIds.isEmpty()) {
        QJsonArray ids;
        for (const QString &id : attachmentIds.mid(0, 10)) {
            if (!id.trimmed().isEmpty()) {
                ids.append(id.trimmed());
            }
        }
        if (!ids.isEmpty()) {
            payload.insert(QStringLiteral("attachment_ids"), ids);
        }
    }

    QList<QPair<QByteArray, QByteArray>> headers;
    if (!requestId.isEmpty()) {
        headers.append({QByteArrayLiteral("Idempotency-Key"),
                        requestId.toUtf8()});
    }
    sendRequest(QStringLiteral("POST"), apiPath(QStringLiteral("/tasks")),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("createTask"),
                {{QStringLiteral("requestId"), requestId},
                 {QStringLiteral("chatId"), chatId},
                 {QStringLiteral("assigneeId"), assigneeId}},
                QByteArrayLiteral("application/json"), headers);
}

void ApiClient::updateTask(const QString &taskId, const QJsonObject &patch)
{
    if (!ensureSession(QStringLiteral("updateTask"))) {
        return;
    }
    if (taskId.isEmpty() || patch.isEmpty()) {
        emit requestFailedDetailed(QStringLiteral("updateTask"),
                                   QStringLiteral("Пустое изменение задания."),
                                   QStringLiteral("VALIDATION"), 0);
        return;
    }
    sendRequest(QStringLiteral("PATCH"),
                apiPath(QStringLiteral("/tasks/%1").arg(taskId)),
                QJsonDocument(patch).toJson(QJsonDocument::Compact), true,
                QStringLiteral("updateTask"),
                {{QStringLiteral("taskId"), taskId}});
}

void ApiClient::changeTaskStatus(const QString &taskId, const QString &status,
                                 const QString &comment)
{
    if (!ensureSession(QStringLiteral("changeTaskStatus"))) {
        return;
    }
    if (taskId.isEmpty()
        || (status != QStringLiteral("in_progress")
            && status != QStringLiteral("done"))) {
        emit requestFailedDetailed(
            QStringLiteral("changeTaskStatus"),
            QStringLiteral("Недопустимый статус задания."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("status"), status);
    if (!comment.trimmed().isEmpty()) {
        payload.insert(QStringLiteral("comment"), comment.trimmed());
    }
    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/tasks/%1/status").arg(taskId)),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("changeTaskStatus"),
                {{QStringLiteral("taskId"), taskId},
                 {QStringLiteral("status"), status}});
}

void ApiClient::cancelTask(const QString &taskId, const QString &reason)
{
    if (!ensureSession(QStringLiteral("cancelTask"))) {
        return;
    }
    if (taskId.isEmpty()) {
        emit requestFailedDetailed(QStringLiteral("cancelTask"),
                                   QStringLiteral("Не указано задание."),
                                   QStringLiteral("VALIDATION"), 0);
        return;
    }
    QJsonObject payload;
    if (!reason.trimmed().isEmpty()) {
        payload.insert(QStringLiteral("reason"), reason.trimmed());
    }
    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/tasks/%1/cancel").arg(taskId)),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("cancelTask"),
                {{QStringLiteral("taskId"), taskId}});
}

void ApiClient::reopenTask(const QString &taskId, const QString &comment)
{
    if (!ensureSession(QStringLiteral("reopenTask"))) {
        return;
    }
    if (taskId.isEmpty()) {
        emit requestFailedDetailed(QStringLiteral("reopenTask"),
                                   QStringLiteral("Не указано задание."),
                                   QStringLiteral("VALIDATION"), 0);
        return;
    }
    QJsonObject payload;
    if (!comment.trimmed().isEmpty()) {
        payload.insert(QStringLiteral("comment"), comment.trimmed());
    }
    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/tasks/%1/reopen").arg(taskId)),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("reopenTask"),
                {{QStringLiteral("taskId"), taskId}});
}

void ApiClient::getSupportInfo(const QString &userId)
{
    if (!ensureSession(QStringLiteral("getSupportInfo"))) {
        return;
    }
    if (userId.isEmpty()) {
        emit requestFailedDetailed(QStringLiteral("getSupportInfo"),
                                   QStringLiteral("Не указан пользователь."),
                                   QStringLiteral("VALIDATION"), 0);
        return;
    }
    sendRequest(QStringLiteral("GET"),
                apiPath(QStringLiteral("/admin/users/%1/support").arg(userId)),
                QByteArray(), true, QStringLiteral("getSupportInfo"),
                {{QStringLiteral("userId"), userId}});
}

void ApiClient::recordRdpAudit(const QString &userId, const QString &host,
                               int port, const QString &client,
                               const QString &note)
{
    if (!ensureSession(QStringLiteral("recordRdpAudit"))) {
        return;
    }
    if (userId.isEmpty() || host.isEmpty() || port < 1 || port > 65535
        || client.isEmpty()) {
        emit requestFailedDetailed(QStringLiteral("recordRdpAudit"),
                                   QStringLiteral("Недостаточно данных для RDP."),
                                   QStringLiteral("VALIDATION"), 0);
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("host"), host);
    payload.insert(QStringLiteral("port"), port);
    payload.insert(QStringLiteral("client"), client);
    if (!note.trimmed().isEmpty()) {
        payload.insert(QStringLiteral("note"), note.trimmed());
    }
    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/admin/users/%1/rdp-audit").arg(userId)),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("recordRdpAudit"),
                {{QStringLiteral("userId"), userId}});
}

void ApiClient::adminListUsers(const QString &query, const QString &status,
                               const QString &role, int limit,
                               const QString &cursor, int offset)
{
    if (!ensureSession(QStringLiteral("adminListUsers"))) {
        return;
    }
    const int safeLimit = qBound(1, limit, 200);
    const int safeOffset = qMax(0, offset);
    const QString path = apiPath(QStringLiteral("/admin/users"))
        + queryParameters({
              {QStringLiteral("query"), query.trimmed()},
              {QStringLiteral("status"), status},
              {QStringLiteral("role"), role},
              {QStringLiteral("limit"), QString::number(safeLimit)},
              {QStringLiteral("cursor"), cursor},
              {QStringLiteral("offset"),
               safeOffset > 0 ? QString::number(safeOffset) : QString()},
          });
    sendRequest(QStringLiteral("GET"), path, QByteArray(), true,
                QStringLiteral("adminListUsers"),
                {{QStringLiteral("cursor"), cursor},
                 {QStringLiteral("offset"), safeOffset},
                 {QStringLiteral("limit"), safeLimit}});
}

void ApiClient::adminCreateUser(const AdminUserDraft &draft,
                                bool generatePassword,
                                const QString &temporaryPassword,
                                const QString &requestId)
{
    if (!ensureSession(QStringLiteral("adminCreateUser"))) {
        return;
    }
    if (draft.username.trimmed().isEmpty()
        || draft.fullName.trimmed().isEmpty()) {
        emit requestFailedDetailed(
            QStringLiteral("adminCreateUser"),
            QStringLiteral("Укажите логин и ФИО сотрудника."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }
    if (!generatePassword && temporaryPassword.size() < 10) {
        emit requestFailedDetailed(
            QStringLiteral("adminCreateUser"),
            QStringLiteral("Временный пароль должен содержать не менее "
                           "10 символов."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }

    QJsonObject payload = draft.toCreateJson();
    payload.insert(QStringLiteral("server_generated"), generatePassword);
    if (!generatePassword) {
        payload.insert(QStringLiteral("temporary_password"),
                       temporaryPassword);
    }

    QString key = requestId;
    if (key.isEmpty()) {
        key = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    const QList<QPair<QByteArray, QByteArray>> headers{
        {QByteArrayLiteral("Idempotency-Key"), key.toUtf8()}};
    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/admin/users")),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("adminCreateUser"),
                {{QStringLiteral("requestId"), key},
                 {QStringLiteral("username"), draft.username.trimmed()}},
                QByteArrayLiteral("application/json"), headers);
}

void ApiClient::adminUpdateUser(const QString &userId,
                                const QJsonObject &patch)
{
    if (!ensureSession(QStringLiteral("adminUpdateUser"))) {
        return;
    }
    if (userId.isEmpty() || patch.isEmpty()) {
        emit requestFailedDetailed(
            QStringLiteral("adminUpdateUser"),
            QStringLiteral("Нет изменений для сохранения."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }
    sendRequest(QStringLiteral("PATCH"),
                apiPath(QStringLiteral("/admin/users/%1").arg(userId)),
                QJsonDocument(patch).toJson(QJsonDocument::Compact), true,
                QStringLiteral("adminUpdateUser"),
                {{QStringLiteral("userId"), userId}});
}

void ApiClient::adminResetPassword(const QString &userId,
                                   bool generatePassword,
                                   const QString &temporaryPassword)
{
    if (!ensureSession(QStringLiteral("adminResetPassword"))) {
        return;
    }
    if (userId.isEmpty()) {
        emit requestFailedDetailed(
            QStringLiteral("adminResetPassword"),
            QStringLiteral("Не указан пользователь."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }
    if (!generatePassword && temporaryPassword.size() < 10) {
        emit requestFailedDetailed(
            QStringLiteral("adminResetPassword"),
            QStringLiteral("Временный пароль должен содержать не менее "
                           "10 символов."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("generate"), generatePassword);
    if (!generatePassword) {
        payload.insert(QStringLiteral("temporary_password"),
                       temporaryPassword);
    }
    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/admin/users/%1/reset-password")
                            .arg(userId)),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("adminResetPassword"),
                {{QStringLiteral("userId"), userId}});
}

void ApiClient::adminRevokeSessions(const QString &userId,
                                    const QString &reason)
{
    if (!ensureSession(QStringLiteral("adminRevokeSessions"))) {
        return;
    }
    if (userId.isEmpty()) {
        emit requestFailedDetailed(
            QStringLiteral("adminRevokeSessions"),
            QStringLiteral("Не указан пользователь."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }
    QJsonObject payload;
    if (!reason.trimmed().isEmpty()) {
        payload.insert(QStringLiteral("reason"), reason.trimmed());
    }
    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/admin/users/%1/revoke-sessions")
                            .arg(userId)),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("adminRevokeSessions"),
                {{QStringLiteral("userId"), userId}});
}

void ApiClient::adminDisableUser(const QString &userId,
                                 const QString &reason)
{
    if (!ensureSession(QStringLiteral("adminDisableUser"))) {
        return;
    }
    if (userId.isEmpty()) {
        emit requestFailedDetailed(
            QStringLiteral("adminDisableUser"),
            QStringLiteral("Не указан пользователь."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }
    QJsonObject payload;
    if (!reason.trimmed().isEmpty()) {
        payload.insert(QStringLiteral("reason"), reason.trimmed());
    }
    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/admin/users/%1/disable").arg(userId)),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("adminDisableUser"),
                {{QStringLiteral("userId"), userId}});
}

void ApiClient::adminEnableUser(const QString &userId)
{
    if (!ensureSession(QStringLiteral("adminEnableUser"))) {
        return;
    }
    if (userId.isEmpty()) {
        emit requestFailedDetailed(
            QStringLiteral("adminEnableUser"),
            QStringLiteral("Не указан пользователь."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }
    const QJsonObject payload{
        {QStringLiteral("status"), QStringLiteral("active")}};
    sendRequest(QStringLiteral("PATCH"),
                apiPath(QStringLiteral("/admin/users/%1").arg(userId)),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("adminEnableUser"),
                {{QStringLiteral("userId"), userId}});
}

void ApiClient::adminDeleteUser(const QString &userId)
{
    if (!ensureSession(QStringLiteral("adminDeleteUser"))) {
        return;
    }
    if (userId.isEmpty()) {
        emit requestFailedDetailed(
            QStringLiteral("adminDeleteUser"),
            QStringLiteral("Не указан пользователь."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }
    sendRequest(QStringLiteral("DELETE"),
                apiPath(QStringLiteral("/admin/users/%1").arg(userId)),
                QByteArray(), true, QStringLiteral("adminDeleteUser"),
                {{QStringLiteral("userId"), userId}});
}

void ApiClient::adminGetStorageSettings()
{
    if (!ensureSession(QStringLiteral("adminGetStorageSettings"))) {
        return;
    }
    sendRequest(QStringLiteral("GET"), apiPath(QStringLiteral("/admin/storage")),
                QByteArray(), true,
                QStringLiteral("adminGetStorageSettings"));
}

void ApiClient::adminUpdateStorageSettings(const StorageSettings &settings,
                                           const QString &requestId)
{
    if (!ensureSession(QStringLiteral("adminUpdateStorageSettings"))) {
        return;
    }
    if (settings.quotaBytes <= 0 || settings.cleanupBytes <= 0) {
        emit requestFailedDetailed(
            QStringLiteral("adminUpdateStorageSettings"),
            QStringLiteral("Некорректные настройки хранилища."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }
    QString key = requestId;
    if (key.isEmpty()) {
        key = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    const QList<QPair<QByteArray, QByteArray>> headers{
        {QByteArrayLiteral("Idempotency-Key"), key.toUtf8()}};
    sendRequest(QStringLiteral("PUT"), apiPath(QStringLiteral("/admin/storage")),
                QJsonDocument(settings.toUpdateJson())
                    .toJson(QJsonDocument::Compact),
                true, QStringLiteral("adminUpdateStorageSettings"),
                {{QStringLiteral("requestId"), key}},
                QByteArrayLiteral("application/json"), headers);
}

void ApiClient::adminGetStorageUsage()
{
    if (!ensureSession(QStringLiteral("adminGetStorageUsage"))) {
        return;
    }
    sendRequest(QStringLiteral("GET"),
                apiPath(QStringLiteral("/admin/storage/usage")), QByteArray(),
                true, QStringLiteral("adminGetStorageUsage"));
}

void ApiClient::adminCleanup(const QString &reason, bool dryRun,
                             const QString &requestId)
{
    if (!ensureSession(QStringLiteral("adminCleanup"))) {
        return;
    }
    QJsonObject payload;
    payload.insert(QStringLiteral("dry_run"), dryRun);
    if (!reason.trimmed().isEmpty()) {
        payload.insert(QStringLiteral("reason"), reason.trimmed());
    }
    QString key = requestId;
    if (key.isEmpty()) {
        key = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    const QList<QPair<QByteArray, QByteArray>> headers{
        {QByteArrayLiteral("Idempotency-Key"), key.toUtf8()}};
    sendRequest(QStringLiteral("POST"),
                apiPath(QStringLiteral("/admin/storage/cleanup")),
                QJsonDocument(payload).toJson(QJsonDocument::Compact), true,
                QStringLiteral("adminCleanup"),
                {{QStringLiteral("requestId"), key}},
                QByteArrayLiteral("application/json"), headers);
}

void ApiClient::adminListAudit(const QString &action, const QString &actorId,
                               const QString &targetUserId,
                               const QString &fromIso,
                               const QString &toIso, int limit,
                               const QString &cursor, int offset)
{
    if (!ensureSession(QStringLiteral("adminListAudit"))) {
        return;
    }
    const int safeLimit = qBound(1, limit, 200);
    const int safeOffset = qMax(0, offset);
    const QString path = apiPath(QStringLiteral("/admin/audit"))
        + queryParameters({
              {QStringLiteral("action"), action.trimmed()},
              {QStringLiteral("actor_id"), actorId.trimmed()},
              {QStringLiteral("target_user_id"), targetUserId.trimmed()},
              {QStringLiteral("from"), fromIso},
              {QStringLiteral("to"), toIso},
              {QStringLiteral("limit"), QString::number(safeLimit)},
              {QStringLiteral("cursor"), cursor},
              {QStringLiteral("offset"),
               safeOffset > 0 ? QString::number(safeOffset) : QString()},
          });
    sendRequest(QStringLiteral("GET"), path, QByteArray(), true,
                QStringLiteral("adminListAudit"),
                {{QStringLiteral("cursor"), cursor},
                 {QStringLiteral("offset"), safeOffset},
                 {QStringLiteral("limit"), safeLimit}});
}

void ApiClient::adminListUserSessions(const QString &userId)
{
    if (!ensureSession(QStringLiteral("adminListUserSessions"))) {
        return;
    }
    if (userId.isEmpty()) {
        emit requestFailedDetailed(
            QStringLiteral("adminListUserSessions"),
            QStringLiteral("Не указан пользователь."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }
    sendRequest(QStringLiteral("GET"),
                apiPath(QStringLiteral("/admin/users/%1/sessions")
                            .arg(userId)),
                QByteArray(), true,
                QStringLiteral("adminListUserSessions"),
                {{QStringLiteral("userId"), userId}});
}

void ApiClient::adminRevokeUserSession(const QString &userId,
                                       const QString &sessionId)
{
    if (!ensureSession(QStringLiteral("adminRevokeUserSession"))) {
        return;
    }
    if (userId.isEmpty() || sessionId.isEmpty()) {
        emit requestFailedDetailed(
            QStringLiteral("adminRevokeUserSession"),
            QStringLiteral("Не указана сессия."),
            QStringLiteral("VALIDATION"), 0);
        return;
    }
    sendRequest(QStringLiteral("DELETE"),
                apiPath(QStringLiteral("/admin/users/%1/sessions/%2")
                            .arg(userId, sessionId)),
                QByteArray(), true,
                QStringLiteral("adminRevokeUserSession"),
                {{QStringLiteral("userId"), userId},
                 {QStringLiteral("sessionId"), sessionId}});
}

void ApiClient::adminFetchStatus()
{
    if (m_baseUrl.isEmpty()) {
        emit requestFailedDetailed(QStringLiteral("adminStatus"),
                                   QStringLiteral("Адрес сервера не задан."),
                                   QStringLiteral("VALIDATION"), 0);
        return;
    }
    sendRequest(QStringLiteral("GET"), apiPath(QStringLiteral("/admin/status")),
                QByteArray(), true, QStringLiteral("adminStatus"));
    sendRequest(QStringLiteral("GET"),
                apiPath(QStringLiteral("/server/info")), QByteArray(), false,
                QStringLiteral("adminStatusInfo"));
}

void ApiClient::clearSession()
{
    // Отменяем незавершённый refresh: его late-response не должен вернуть
    // только что завершённую сессию.
    QNetworkReply *refreshReply = m_refreshReply;
    m_refreshReply = nullptr;
    m_refreshing = false;
    if (refreshReply) {
        refreshReply->abort();
    }

    m_refreshTimer->stop();
    m_pendingRequests.clear();
    const auto downloads = m_downloads;
    m_downloads.clear();
    for (const QPointer<QNetworkReply> &reply : downloads) {
        if (reply) {
            reply->setProperty("lc_canceled", true);
            reply->abort();
        }
    }
    m_uploadTotals.clear();
    m_accessToken.clear();
    m_refreshToken.clear();
    m_userId.clear();
    m_username.clear();
    m_accessExpiresAtMs = 0;
    m_mustChangePassword = false;
    clearPersistedSession();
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
    const QUrl replyUrl = reply->url();
    const QSslConfiguration sslConfiguration = reply->sslConfiguration();
    const QString sslErrorsDetail = reply->property("lc_tls_error").toString();
    const QVariantMap context = reply->property("lc_context").toMap();
    const QString requestMethod = reply->property("lc_method").toString();
    const QString requestPath = reply->property("lc_path").toString();
    const QByteArray requestBody = reply->property("lc_body").toByteArray();
    const QString requestAccessToken =
        reply->property("lc_access_token").toString();
    const bool authenticated =
        reply->property("lc_authenticated").toBool();
    const bool retried = reply->property("lc_retried").toBool();
    const QByteArray requestContentType =
        reply->property("lc_content_type").toByteArray();
    const QList<QPair<QByteArray, QByteArray>> requestHeaders =
        headersFromVariant(reply->property("lc_extra_headers"));

    // Поздний ответ отменённого refresh (например, после logout) игнорируем,
    // иначе он мог бы «воскресить» сессию.
    if (operation == QStringLiteral("refresh") && m_refreshReply != reply) {
        reply->deleteLater();
        return;
    }

    const QString tlsError = tlsVerificationError(
        replyUrl, networkError, sslConfiguration, sslErrorsDetail);

    if (operation == QStringLiteral("refresh")) {
        m_refreshReply = nullptr;
        reply->deleteLater();

        if (!tlsError.isEmpty()) {
            finishRefreshFailure(tlsError, false);
            return;
        }
        if (httpStatus >= 400) {
            QString code;
            const QString message = serverErrorMessage(httpStatus, body, &code);
            const bool rejected = httpStatus == 401 || httpStatus == 403
                || code == QStringLiteral("AUTH_INVALID")
                || code == QStringLiteral("AUTH_EXPIRED")
                || code == QStringLiteral("USER_DISABLED");
            finishRefreshFailure(message, rejected);
            return;
        }
        if (networkError != QNetworkReply::NoError) {
            finishRefreshFailure(networkErrorMessage(networkError), false);
            return;
        }

        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
        if (parseError.error != QJsonParseError::NoError
            || !document.isObject()) {
            finishRefreshFailure(
                QStringLiteral("Сервер вернул некорректный ответ на обновление сессии."),
                false);
            return;
        }

        const QJsonObject object = document.object();
        const QString accessToken =
            object.value(QStringLiteral("access_token")).toString();
        const QString refreshToken =
            object.value(QStringLiteral("refresh_token")).toString();
        if (accessToken.isEmpty() || refreshToken.isEmpty()) {
            finishRefreshFailure(
                QStringLiteral("Сервер вернул неполную пару токенов."), false);
            return;
        }

        m_accessToken = accessToken;
        m_refreshToken = refreshToken;
        m_mustChangePassword =
            object.value(QStringLiteral("must_change_password")).toBool(false);
        const qint64 expiresIn =
            static_cast<qint64>(object.value(QStringLiteral("access_expires_in"))
                                    .toDouble());
        m_accessExpiresAtMs = expiresIn > 0
            ? QDateTime::currentMSecsSinceEpoch() + expiresIn * 1000
            : 0;
        m_refreshing = false;
        persistSession();
        scheduleProactiveRefresh();
        emit sessionRefreshed();
        if (m_mustChangePassword) {
            emit passwordChangeRequired();
        }
        replayPendingRequests();
        return;
    }

    reply->deleteLater();

    if (!tlsError.isEmpty()) {
        emitFailureFor(operation, context, tlsError,
                       QStringLiteral("TLS"), 0, false);
        return;
    }

    // Health при degraded отвечает 503, но тело — валидный Health. Для
    // admin-статуса это полезные данные, а не сетевая ошибка.
    if (operation == QStringLiteral("adminStatusHealth") && httpStatus == 503
        && !body.trimmed().isEmpty()) {
        const QJsonDocument document = QJsonDocument::fromJson(body);
        if (document.isObject()) {
            m_adminStatus =
                AdminServerStatus::fromHealth(document.object(), m_adminStatus);
            emit adminStatusReceived(m_adminStatus);
            return;
        }
    }

    // Старый сервер без /admin/status: показываем хотя бы публичный /health.
    if (operation == QStringLiteral("adminStatus") && httpStatus == 404) {
        sendRequest(QStringLiteral("GET"), apiPath(QStringLiteral("/health")),
                    QByteArray(), false,
                    QStringLiteral("adminStatusHealth"));
        return;
    }

    // HTTP-статус проверяем раньше reply->error(): для 4xx/5xx Qt выставляет
    // AuthenticationRequiredError/ContentAccessDenied и т.п., и иначе 401
    // никогда не доходил бы до refresh-ветки.
    if (httpStatus >= 400) {
        // 401 при наличии refresh-токена: один refresh, затем повтор исходного
        // запроса. Single-flight гарантирует, что параллельные 401 не создадут
        // несколько refresh-запросов (ротация делает второй недействительным).
        if (httpStatus == 401 && authenticated && !retried
            && operation != QStringLiteral("login")
            && operation != QStringLiteral("logout")
            && operation != QStringLiteral("changePassword")
            && !m_refreshToken.isEmpty()) {
            // Пока запрос летел, токен уже обновился (например, параллельный
            // 401 успел сделать refresh). Не запускаем второй refresh — повторяем
            // запрос с актуальным access-токеном.
            if (!requestAccessToken.isEmpty() && !m_accessToken.isEmpty()
                && requestAccessToken != m_accessToken) {
                QNetworkReply *retry = sendRequest(
                    requestMethod, requestPath, requestBody, true, operation,
                    context, requestContentType, requestHeaders);
                if (retry) {
                    retry->setProperty("lc_retried", true);
                }
                return;
            }

            queuePendingRequest(requestMethod, requestPath, requestBody,
                                operation, context, requestContentType,
                                requestHeaders);
            if (!m_refreshing) {
                refreshSession();
            }
            return;
        }

        QString code;
        QString message = serverErrorMessage(httpStatus, body, &code);
        if (operation == QStringLiteral("changePassword")
            && code == QStringLiteral("AUTH_INVALID")) {
            // Для смены пароля 401 означает неверный текущий пароль, а не
            // неудачный вход; не показываем общий текст логина.
            message = QStringLiteral("Неверный текущий пароль.");
        }
        if (code == QStringLiteral("PASSWORD_CHANGE_REQUIRED")
            && operation != QStringLiteral("changePassword")) {
            // Не показываем одну и ту же ошибку на каждое действие: MainWindow
            // открывает модальную смену пароля, остальные запросы тихо ждут.
            m_mustChangePassword = true;
            emit passwordChangeRequired();
            return;
        }
        const bool retryable = httpStatus == 429 || httpStatus >= 500;
        emitFailureFor(operation, context, message, code, httpStatus, retryable);
        return;
    }

    if (networkError != QNetworkReply::NoError) {
        emitFailureFor(operation, context, networkErrorMessage(networkError),
                       QStringLiteral("NETWORK"), 0, true);
        return;
    }

    if (operation == QStringLiteral("logout")) {
        emit logoutSucceeded();
        return;
    }

    if (httpStatus == 204) {
        if (operation == QStringLiteral("changePassword")) {
            m_mustChangePassword = false;
            emit passwordChanged();
        } else if (operation == QStringLiteral("checkForUpdate")) {
            emit clientUpdateChecked(QJsonObject{
                {QStringLiteral("update_available"), false}});
        } else if (operation == QStringLiteral("uploadChunk")) {
            const QString localId =
                context.value(QStringLiteral("localId")).toString();
            const QString uploadId =
                context.value(QStringLiteral("uploadId")).toString();
            qint64 received = reply->rawHeader("X-Upload-Received").toLongLong();
            if (received <= 0) {
                received = context.value(QStringLiteral("offset")).toLongLong()
                    + context.value(QStringLiteral("chunkBytes")).toLongLong();
            }
            emit uploadChunkAccepted(localId, uploadId, received);
        } else if (operation == QStringLiteral("cancelUpload")) {
            const QString uploadId =
                context.value(QStringLiteral("uploadId")).toString();
            m_uploadTotals.remove(uploadId);
            emit uploadCanceled(
                context.value(QStringLiteral("localId")).toString(), uploadId);
        } else if (operation == QStringLiteral("unsave")) {
            emit savedRemoved(
                context.value(QStringLiteral("savedId")).toString());
        } else if (operation == QStringLiteral("unpinChat")) {
            emit chatUnpinned(
                context.value(QStringLiteral("chatId")).toString());
        } else if (operation == QStringLiteral("adminRevokeSessions")) {
            emit adminSessionsRevoked(
                context.value(QStringLiteral("userId")).toString(), -1);
        } else if (operation == QStringLiteral("adminDeleteUser")) {
            emit adminUserDeleted(
                context.value(QStringLiteral("userId")).toString());
        } else if (operation == QStringLiteral("adminRevokeUserSession")) {
            emit adminSessionRevoked(
                context.value(QStringLiteral("userId")).toString(),
                context.value(QStringLiteral("sessionId")).toString());
        }
        return;
    }

    if (operation == QStringLiteral("unpinChat")) {
        emit chatUnpinned(context.value(QStringLiteral("chatId")).toString());
        return;
    }

    if (body.trimmed().isEmpty()) {
        if (operation == QStringLiteral("health")) {
            emit healthSucceeded(QJsonObject());
            return;
        }
        if (operation == QStringLiteral("checkForUpdate")) {
            emit clientUpdateChecked(QJsonObject{
                {QStringLiteral("update_available"), false}});
            return;
        }
        emitFailureFor(operation, context,
                       QStringLiteral("Сервер вернул пустой ответ."),
                       QStringLiteral("INVALID_RESPONSE"), httpStatus, false);
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        emitFailureFor(
            operation, context,
            QStringLiteral("Некорректный ответ сервера: ожидался JSON-объект."),
            QStringLiteral("INVALID_RESPONSE"), httpStatus, false);
        return;
    }

    const QJsonObject object = document.object();

    if (operation == QStringLiteral("login")) {
        const QString token = object.value(QStringLiteral("access_token")).toString();
        if (token.isEmpty()) {
            emitFailureFor(operation, context,
                           QStringLiteral("Сервер не вернул токен доступа."),
                           QStringLiteral("INVALID_RESPONSE"), httpStatus, false);
            return;
        }

        const QJsonObject user = object.value(QStringLiteral("user")).toObject();
        m_accessToken = token;
        m_refreshToken = object.value(QStringLiteral("refresh_token")).toString();
        m_userId = user.value(QStringLiteral("id")).toString();
        m_username = user.value(QStringLiteral("username")).toString();
        const qint64 expiresIn = static_cast<qint64>(
            object.value(QStringLiteral("access_expires_in")).toDouble());
        m_accessExpiresAtMs = expiresIn > 0
            ? QDateTime::currentMSecsSinceEpoch() + expiresIn * 1000
            : 0;
        persistSession();
        scheduleProactiveRefresh();
        m_mustChangePassword =
            object.value(QStringLiteral("must_change_password")).toBool(false);
        emit loginSucceeded(user,
                            object.value(QStringLiteral("server")).toObject(),
                            m_mustChangePassword);
        return;
    }

    if (operation == QStringLiteral("changePassword")) {
        m_mustChangePassword = false;
        emit passwordChanged();
        return;
    }

    if (operation == QStringLiteral("checkForUpdate")) {
        emit clientUpdateChecked(object);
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
        const QString userId = user.value(QStringLiteral("id")).toString();
        const QString username = user.value(QStringLiteral("username")).toString();
        if (!userId.isEmpty()) {
            m_userId = userId;
        }
        if (!username.isEmpty()) {
            m_username = username;
        }
        // Обновляем привязку SecureStore, если профиль переименован/уточнён.
        if (!m_refreshToken.isEmpty()) {
            persistSession();
        }
        emit meReceived(user);
        return;
    }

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

    if (operation == QStringLiteral("createDirectChat")
        || operation == QStringLiteral("createGroupChat")) {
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

    if (operation == QStringLiteral("startPairing")) {
        emit pairingStarted(object);
        return;
    }

    if (operation == QStringLiteral("startUpload")) {
        const QString localId =
            context.value(QStringLiteral("localId")).toString();
        const UploadSession session = UploadSession::fromJson(object);
        if (!session.isValid()) {
            const QString message =
                QStringLiteral("Сервер не вернул сессию загрузки.");
            emit uploadFailed(localId, QString(), message,
                              QStringLiteral("INVALID_RESPONSE"), false);
            emit requestFailedDetailed(operation, message,
                                       QStringLiteral("INVALID_RESPONSE"), 0);
            return;
        }
        m_uploadTotals.insert(session.id, {localId, session.size});
        emit uploadStarted(localId, session);
        return;
    }

    if (operation == QStringLiteral("completeUpload")) {
        const QString localId =
            context.value(QStringLiteral("localId")).toString();
        const QString uploadId =
            context.value(QStringLiteral("uploadId")).toString();
        const QJsonObject uploadObject =
            object.value(QStringLiteral("upload")).toObject();
        const QJsonObject attachmentObject =
            object.value(QStringLiteral("attachment")).toObject();
        const UploadSession session = UploadSession::fromJson(uploadObject);
        const Attachment attachment =
            Attachment::fromJson(attachmentObject);
        if (!attachment.isValid()) {
            const QString message =
                QStringLiteral("Сервер не вернул вложение после загрузки.");
            emit uploadFailed(localId, uploadId, message,
                              QStringLiteral("INVALID_RESPONSE"), false);
            emit requestFailedDetailed(operation, message,
                                       QStringLiteral("INVALID_RESPONSE"), 0);
            return;
        }
        m_uploadTotals.remove(uploadId);
        emit uploadCompleted(localId, session, attachment);
        return;
    }

    if (operation == QStringLiteral("saveMessage")) {
        const QString messageId =
            context.value(QStringLiteral("messageId")).toString();
        emit messageSaved(messageId, parseSavedItems(object));
        return;
    }

    if (operation == QStringLiteral("saveFile")) {
        const QString attachmentId =
            context.value(QStringLiteral("attachmentId")).toString();
        const SavedItem item = SavedItem::fromJson(object);
        if (!item.isValid()) {
            const QString message =
                QStringLiteral("Сервер не вернул элемент «Избранного».");
            emit requestFailedDetailed(operation, message,
                                       QStringLiteral("INVALID_RESPONSE"), 0);
            emit requestFailed(operation, message);
            return;
        }
        emit fileSaved(attachmentId, item);
        return;
    }

    if (operation == QStringLiteral("listSaved")) {
        emit savedItemsReceived(
            parseSavedItems(object),
            object.value(QStringLiteral("has_more")).toBool(),
            stringProperty(object, QStringLiteral("next_cursor")),
            stringProperty(object, QStringLiteral("retention_notice")));
        return;
    }

    if (operation == QStringLiteral("listTasks")) {
        const QString role = context.value(QStringLiteral("role")).toString();
        emit tasksReceived(role, parseTasks(object),
                           object.value(QStringLiteral("has_more")).toBool(),
                           stringProperty(object, QStringLiteral("next_cursor")));
        return;
    }

    if (operation == QStringLiteral("createTask")) {
        const QString requestId =
            context.value(QStringLiteral("requestId")).toString();
        const Task task =
            Task::fromJson(object.value(QStringLiteral("task")).toObject());
        const Message card =
            Message::fromJson(object.value(QStringLiteral("message")).toObject());
        if (!task.isValid()) {
            const QString message =
                QStringLiteral("Сервер не вернул созданное задание.");
            emit requestFailedDetailed(operation, message,
                                       QStringLiteral("INVALID_RESPONSE"), 0);
            emit requestFailed(operation, message);
            return;
        }
        emit taskCreated(requestId, task, card,
                         int64Property(object, QStringLiteral("seq")));
        return;
    }

    if (operation == QStringLiteral("updateTask")
        || operation == QStringLiteral("changeTaskStatus")
        || operation == QStringLiteral("cancelTask")
        || operation == QStringLiteral("reopenTask")) {
        const Task task = Task::fromJson(object);
        if (!task.isValid()) {
            const QString message =
                QStringLiteral("Сервер не вернул задание.");
            emit requestFailedDetailed(operation, message,
                                       QStringLiteral("INVALID_RESPONSE"), 0);
            emit requestFailed(operation, message);
            return;
        }
        if (operation == QStringLiteral("updateTask")) {
            emit taskUpdated(task);
        } else if (operation == QStringLiteral("changeTaskStatus")) {
            emit taskStatusChanged(task);
        } else if (operation == QStringLiteral("cancelTask")) {
            emit taskCancelled(task);
        } else {
            emit taskReopened(task);
        }
        return;
    }

    if (operation == QStringLiteral("adminStatus")) {
        m_adminStatus =
            AdminServerStatus::fromAdminStatus(object, m_adminStatus);
        emit adminStatusReceived(m_adminStatus);
        return;
    }

    if (operation == QStringLiteral("adminStatusHealth")) {
        m_adminStatus =
            AdminServerStatus::fromHealth(object, m_adminStatus);
        emit adminStatusReceived(m_adminStatus);
        return;
    }

    if (operation == QStringLiteral("adminStatusInfo")) {
        m_adminStatus =
            AdminServerStatus::fromServerInfo(object, m_adminStatus);
        emit adminStatusReceived(m_adminStatus);
        return;
    }

    if (operation == QStringLiteral("adminListUsers")) {
        const QVector<AdminUser> users = parseAdminUsers(object);
        const int offset = context.value(QStringLiteral("offset")).toInt();
        const bool contractPage =
            object.contains(QStringLiteral("has_more"));
        bool hasMore = contractPage
            ? object.value(QStringLiteral("has_more")).toBool()
            : false;
        int nextOffset = offset + users.size();
        if (!contractPage && object.contains(QStringLiteral("total"))) {
            const int total =
                object.value(QStringLiteral("total")).toInt();
            hasMore = nextOffset < total;
        }
        emit adminUsersReceived(
            users, hasMore,
            stringProperty(object, QStringLiteral("next_cursor")),
            nextOffset);
        return;
    }

    if (operation == QStringLiteral("adminCreateUser")) {
        const QJsonObject userObject =
            object.value(QStringLiteral("user")).isObject()
                ? object.value(QStringLiteral("user")).toObject()
                : object;
        const AdminUser user = AdminUser::fromJson(userObject);
        if (!user.isValid()) {
            const QString message =
                QStringLiteral("Сервер не вернул созданного пользователя.");
            emit requestFailedDetailed(operation, message,
                                       QStringLiteral("INVALID_RESPONSE"), 0);
            emit requestFailed(operation, message);
            return;
        }
        emit adminUserCreated(
            user, stringProperty(object, QStringLiteral("temporary_password")),
            object.value(QStringLiteral("must_change_password")).toBool(true),
            context.value(QStringLiteral("requestId")).toString());
        return;
    }

    if (operation == QStringLiteral("adminUpdateUser")
        || operation == QStringLiteral("adminDisableUser")
        || operation == QStringLiteral("adminEnableUser")) {
        const QJsonObject userObject =
            object.value(QStringLiteral("user")).isObject()
                ? object.value(QStringLiteral("user")).toObject()
                : object;
        const AdminUser user = AdminUser::fromJson(userObject);
        if (!user.isValid()) {
            const QString message =
                QStringLiteral("Сервер не вернул пользователя.");
            emit requestFailedDetailed(operation, message,
                                       QStringLiteral("INVALID_RESPONSE"), 0);
            emit requestFailed(operation, message);
            return;
        }
        if (operation == QStringLiteral("adminDisableUser")) {
            emit adminUserDisabled(user);
        } else if (operation == QStringLiteral("adminEnableUser")) {
            emit adminUserEnabled(user);
        } else {
            emit adminUserUpdated(user);
        }
        return;
    }

    if (operation == QStringLiteral("adminResetPassword")) {
        emit adminPasswordReset(
            context.value(QStringLiteral("userId")).toString(),
            stringProperty(object, QStringLiteral("temporary_password")),
            object.value(QStringLiteral("must_change_password")).toBool(true));
        return;
    }

    if (operation == QStringLiteral("adminRevokeSessions")) {
        emit adminSessionsRevoked(
            context.value(QStringLiteral("userId")).toString(),
            object.value(QStringLiteral("revoked_count")).toInt());
        return;
    }

    if (operation == QStringLiteral("adminListUserSessions")) {
        emit adminSessionsReceived(
            context.value(QStringLiteral("userId")).toString(),
            parseAdminSessions(object));
        return;
    }

    if (operation == QStringLiteral("adminRevokeUserSession")) {
        emit adminSessionRevoked(
            context.value(QStringLiteral("userId")).toString(),
            context.value(QStringLiteral("sessionId")).toString());
        return;
    }

    if (operation == QStringLiteral("adminGetStorageSettings")) {
        const StorageSettings settings = StorageSettings::fromJson(object);
        if (!settings.isValid()) {
            const QString message =
                QStringLiteral("Сервер не вернул настройки хранилища.");
            emit requestFailedDetailed(operation, message,
                                       QStringLiteral("INVALID_RESPONSE"), 0);
            emit requestFailed(operation, message);
            return;
        }
        emit adminStorageSettingsReceived(settings);
        return;
    }

    if (operation == QStringLiteral("adminUpdateStorageSettings")) {
        const StorageSettings settings = StorageSettings::fromJson(object);
        if (!settings.isValid()) {
            const QString message =
                QStringLiteral("Сервер не вернул сохранённые настройки.");
            emit requestFailedDetailed(operation, message,
                                       QStringLiteral("INVALID_RESPONSE"), 0);
            emit requestFailed(operation, message);
            return;
        }
        emit adminStorageSettingsUpdated(settings);
        return;
    }

    if (operation == QStringLiteral("adminGetStorageUsage")) {
        emit adminStorageUsageReceived(StorageUsage::fromJson(object));
        return;
    }

    if (operation == QStringLiteral("adminCleanup")) {
        const CleanupRun run = CleanupRun::fromJson(object);
        if (!run.isValid()) {
            const QString message =
                QStringLiteral("Сервер не вернул запуск очистки.");
            emit requestFailedDetailed(operation, message,
                                       QStringLiteral("INVALID_RESPONSE"), 0);
            emit requestFailed(operation, message);
            return;
        }
        emit adminCleanupStarted(run);
        return;
    }

    if (operation == QStringLiteral("adminListAudit")) {
        const QVector<AuditEntry> entries = parseAuditEntries(object);
        const int offset = context.value(QStringLiteral("offset")).toInt();
        const int limit = context.value(QStringLiteral("limit")).toInt();
        const bool contractPage =
            object.contains(QStringLiteral("has_more"));
        const bool hasMore = contractPage
            ? object.value(QStringLiteral("has_more")).toBool()
            : (limit > 0 && entries.size() >= limit);
        emit adminAuditReceived(
            entries, hasMore,
            stringProperty(object, QStringLiteral("next_cursor")),
            offset + entries.size());
        return;
    }

    if (operation == QStringLiteral("getSupportInfo")) {
        const QString userId =
            context.value(QStringLiteral("userId")).toString();
        emit supportInfoReceived(userId, object);
        return;
    }

    if (operation == QStringLiteral("updateRdpProfile")) {
        const QJsonObject user = object.value(QStringLiteral("user")).isObject()
            ? object.value(QStringLiteral("user")).toObject()
            : object;
        if (user.isEmpty()
            || (!user.contains(QStringLiteral("rdp_enabled"))
                && !user.contains(QStringLiteral("id")))) {
            const QString message =
                QStringLiteral("Сервер не вернул обновлённый профиль RDP.");
            emit requestFailedDetailed(operation, message,
                                       QStringLiteral("INVALID_RESPONSE"), 0);
            emit requestFailed(operation, message);
            return;
        }
        const QString userId = user.value(QStringLiteral("id")).toString();
        const QString username = user.value(QStringLiteral("username")).toString();
        if (!userId.isEmpty()) {
            m_userId = userId;
        }
        if (!username.isEmpty()) {
            m_username = username;
        }
        emit rdpProfileUpdated(user);
        return;
    }

    if (operation == QStringLiteral("recordRdpAudit")) {
        const QString userId =
            context.value(QStringLiteral("userId")).toString();
        emit rdpAuditRecorded(userId, object);
        return;
    }
}

void ApiClient::emitFailureFor(const QString &operation,
                               const QVariantMap &context,
                               const QString &message, const QString &code,
                               int httpStatus, bool retryable)
{
    if (httpStatus == 401 && operation != QStringLiteral("login")
        && operation != QStringLiteral("logout")
        && operation != QStringLiteral("refresh")
        && operation != QStringLiteral("health")
        && operation != QStringLiteral("changePassword")) {
        emit unauthorized(operation);
    }

    if (operation == QStringLiteral("sendMessage")) {
        const QString chatId = context.value(QStringLiteral("chatId")).toString();
        const QString clientMsgId =
            context.value(QStringLiteral("clientMsgId")).toString();
        if (!clientMsgId.isEmpty()) {
            emit sendMessageFailed(chatId, clientMsgId, message, retryable);
        }
    }

    if (operation == QStringLiteral("startUpload")
        || operation == QStringLiteral("uploadChunk")
        || operation == QStringLiteral("completeUpload")) {
        emit uploadFailed(context.value(QStringLiteral("localId")).toString(),
                          context.value(QStringLiteral("uploadId")).toString(),
                          message, code, retryable);
    }

    emit requestFailedDetailed(operation, message, code, httpStatus);
    emit requestFailed(operation, message);
}

void ApiClient::queuePendingRequest(
    const QString &method, const QString &path, const QByteArray &body,
    const QString &operation, const QVariantMap &context,
    const QByteArray &contentType,
    const QList<QPair<QByteArray, QByteArray>> &extraHeaders)
{
    PendingRequest pending;
    pending.method = method;
    pending.path = path;
    pending.body = body;
    pending.authenticated = true;
    pending.operation = operation;
    pending.context = context;
    pending.contentType = contentType;
    pending.extraHeaders = extraHeaders;
    m_pendingRequests.append(pending);

    // Защита от неограниченного роста при патологической серии 401.
    constexpr int kMaxPendingRequests = 64;
    while (m_pendingRequests.size() > kMaxPendingRequests) {
        m_pendingRequests.removeFirst();
    }
}

void ApiClient::replayPendingRequests()
{
    const QVector<PendingRequest> pending = m_pendingRequests;
    m_pendingRequests.clear();
    for (const PendingRequest &request : pending) {
        QNetworkReply *reply = sendRequest(
            request.method, request.path, request.body, request.authenticated,
            request.operation, request.context, request.contentType,
            request.extraHeaders);
        if (reply) {
            reply->setProperty("lc_retried", true);
        }
    }
}

void ApiClient::finishRefreshFailure(const QString &message,
                                     bool sessionRejected)
{
    m_refreshing = false;
    m_refreshReply = nullptr;

    const QVector<PendingRequest> pending = m_pendingRequests;
    m_pendingRequests.clear();

    if (sessionRejected) {
        clearSession();
        emit refreshFailed(message, true);
        if (pending.isEmpty()) {
            emit unauthorized(QStringLiteral("refresh"));
        }
        for (const PendingRequest &request : pending) {
            emitFailureFor(request.operation, request.context, message,
                           QStringLiteral("AUTH_EXPIRED"), 401, false);
        }
        return;
    }

    // Сеть/5xx/ошибка TLS: refresh-токен мог остаться валидным. Не разлогиниваем
    // пользователя, но сообщаем об ошибке и повторяем refresh позже.
    emit refreshFailed(message, false);
    for (const PendingRequest &request : pending) {
        emitFailureFor(request.operation, request.context, message,
                       QStringLiteral("NETWORK"), 0, true);
    }
    if (!m_refreshToken.isEmpty()) {
        scheduleRefreshRetry();
    }
}

void ApiClient::scheduleProactiveRefresh()
{
    m_refreshTimer->stop();
    if (m_refreshToken.isEmpty() || m_accessExpiresAtMs <= 0) {
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // Обновляем access-токен заранее (за минуту до истечения), чтобы не
    // зависеть от 401/WS 4401. 15 секунд — нижняя граница для очень коротких
    // тестовых TTL.
    qint64 delay = m_accessExpiresAtMs - now - 60000;
    const qint64 minDelay = 15000;
    const qint64 maxDelay = 6LL * 60 * 60 * 1000;
    delay = qBound(minDelay, delay, maxDelay);
    m_refreshTimer->start(static_cast<int>(delay));
}

void ApiClient::scheduleRefreshRetry(int delayMs)
{
    if (m_refreshToken.isEmpty()) {
        return;
    }
    m_refreshTimer->start(qBound(5000, delayMs, 300000));
}

void ApiClient::persistSession()
{
    if (m_refreshToken.isEmpty() || m_baseUrl.isEmpty()
        || m_userId.isEmpty() || m_username.isEmpty()) {
        return;
    }

    SecureSession session;
    session.serverUrl = m_baseUrl;
    session.userId = m_userId;
    session.username = m_username;
    session.refreshToken = m_refreshToken;

    SecureStore store;
    QString error;
    if (!store.save(session, &error)) {
        qWarning() << "Не удалось сохранить сессию:" << error;
    }
}

void ApiClient::clearPersistedSession()
{
    SecureStore store;
    store.clear();
}

QString ApiClient::tlsVerificationError(const QUrl &url,
                                        QNetworkReply::NetworkError networkError,
                                        const QSslConfiguration &configuration,
                                        const QString &sslErrorsDetail) const
{
    if (url.scheme() != QStringLiteral("https")) {
        return QString();
    }

    const bool tlsProblem =
        networkError == QNetworkReply::SslHandshakeFailedError
        || !sslErrorsDetail.isEmpty();
    if (networkError != QNetworkReply::NoError && !tlsProblem) {
        // ConnectionRefused/HostNotFound и т.п. — не проблема сертификата.
        return QString();
    }

    if (!m_tlsFingerprint.isEmpty()) {
        QString fingerprintError;
        if (!TlsConfig::verifyPeerFingerprint(configuration, m_tlsFingerprint,
                                              &fingerprintError)) {
            return fingerprintError;
        }
    }

    if (tlsProblem) {
        if (!sslErrorsDetail.isEmpty()) {
            return sslErrorsDetail;
        }
        return networkErrorMessage(QNetworkReply::SslHandshakeFailedError);
    }
    return QString();
}

QString ApiClient::serverErrorMessage(int httpStatus, const QByteArray &body,
                                      QString *codeOut)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);

    QString code;
    QString serverMessage;
    QJsonObject details;
    if (parseError.error == QJsonParseError::NoError && document.isObject()) {
        const QJsonObject object = document.object();
        code = object.value(QStringLiteral("code")).toString();
        serverMessage = object.value(QStringLiteral("message")).toString().trimmed();
        details = object.value(QStringLiteral("details")).toObject();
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
        QString message = QStringLiteral(
            "Недостаточно места в хранилище: квота на сегодня исчерпана. "
            "Файл не загружен.");
        const qint64 quota = int64Property(
            details, QStringLiteral("quota_effective_today"));
        const qint64 used = int64Property(details, QStringLiteral("used_bytes"));
        const qint64 reserved =
            int64Property(details, QStringLiteral("reserved_bytes"));
        const qint64 requested =
            int64Property(details, QStringLiteral("requested_bytes"));
        if (quota > 0) {
            message += QStringLiteral(" Занято %1 из %2 (резерв %3)")
                           .arg(formatByteSize(used), formatByteSize(quota),
                                formatByteSize(reserved));
            if (requested > 0) {
                message += QStringLiteral(", для файла нужно %1")
                               .arg(formatByteSize(requested));
            }
            message += QLatin1Char('.');
        }
        return message;
    }
    if (code == QStringLiteral("DISK_FULL")) {
        QString message = QStringLiteral(
            "На сервере закончилось свободное место на диске. Файл не загружен; "
            "повторите позже или обратитесь к администратору.");
        const qint64 diskFree =
            int64Property(details, QStringLiteral("disk_free_bytes"));
        if (diskFree > 0) {
            message += QStringLiteral(" Свободно: %1.")
                           .arg(formatByteSize(diskFree));
        }
        return message;
    }
    if (code == QStringLiteral("UPLOAD_INCOMPLETE")) {
        return QStringLiteral("Загрузка файла не завершена: сервер получил не все байты.");
    }
    if (code == QStringLiteral("CLEANUP_IN_PROGRESS")) {
        QString message = QStringLiteral(
            "Сервер освобождает место (очистка хранилища). Загрузка не начата; "
            "повторите через несколько секунд.");
        const qint64 retryAfter =
            int64Property(details, QStringLiteral("retry_after_seconds"));
        if (retryAfter > 0) {
            message += QStringLiteral(" Рекомендуемая пауза: %1 с.")
                           .arg(retryAfter);
        }
        return message;
    }
    if (code == QStringLiteral("UPLOAD_EXPIRED")) {
        return QStringLiteral(
            "Сессия загрузки истекла или отменена. Выберите файл заново.");
    }
    if (code == QStringLiteral("FILE_GONE")) {
        return QStringLiteral(
            "Файл удалён или больше недоступен (возможно, автоочисткой).");
    }
    if (code == QStringLiteral("FILE_TOO_LARGE")) {
        const qint64 maxBytes =
            int64Property(details, QStringLiteral("max_file_bytes"));
        if (maxBytes > 0) {
            return QStringLiteral("Файл больше допустимого размера (%1).")
                .arg(formatByteSize(maxBytes));
        }
        return QStringLiteral("Файл больше допустимого размера.");
    }
    if (code == QStringLiteral("CHUNK_TOO_LARGE")) {
        return QStringLiteral("Чанк больше заявленного размера файла.");
    }
    if (code == QStringLiteral("OFFSET_MISMATCH")) {
        const qint64 expected =
            int64Property(details, QStringLiteral("expected_offset"));
        if (expected > 0) {
            return QStringLiteral(
                "Сервер ожидает продолжение загрузки с другого offset (%1). "
                "Загрузка будет перезапущена.")
                .arg(formatByteSize(expected));
        }
        return QStringLiteral(
            "Сервер ожидает другой offset загрузки. Загрузка будет перезапущена.");
    }
    if (code == QStringLiteral("PROTECTED_FILE")) {
        return QStringLiteral(
            "Файл защищён активным заданием и не может быть удалён или изменён.");
    }
    if (code == QStringLiteral("SERVICE_UNAVAILABLE")) {
        return QStringLiteral("Сервер временно недоступен. Повторите позже.");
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
    if (code == QStringLiteral("PAIRING_INVALID")) {
        return QStringLiteral("Pairing-токен не распознан.");
    }
    if (code == QStringLiteral("PAIRING_EXPIRED")) {
        return QStringLiteral("Срок действия pairing-токена истёк.");
    }
    if (code == QStringLiteral("PAIRING_ALREADY_REDEEMED")) {
        return QStringLiteral("Pairing-токен уже использован.");
    }
    if (code == QStringLiteral("IDEMPOTENCY_MISMATCH")) {
        return QStringLiteral("Сообщение с таким идентификатором уже существует.");
    }
    if (code == QStringLiteral("INTERNAL")) {
        return QStringLiteral("Внутренняя ошибка сервера.");
    }
    if (code == QStringLiteral("RDP_DISABLED")) {
        return QStringLiteral(
            "Пользователь не разрешил RDP-подключение (opt-in выключен).");
    }
    if (code == QStringLiteral("RDP_NOT_CONFIGURED")) {
        return QStringLiteral(
            "RDP не настроен: не задан хост или порт подключения.");
    }
    if (code == QStringLiteral("RDP_TARGET_MISMATCH")) {
        return QStringLiteral(
            "Адрес RDP не совпадает с сохранёнными настройками пользователя.");
    }
    if (code == QStringLiteral("VALIDATION")) {
        // Сервер присылает details.fields: {"rdp_host": "..."} для PATCH /me
        // и других форм. Показываем понятный текст поля, а не общий
        // «Ошибка валидации».
        QJsonObject fields = details.value(QStringLiteral("fields")).toObject();
        if (fields.isEmpty()) {
            fields = details;
        }
        const QStringList preferredKeys{
            QStringLiteral("rdp_host"), QStringLiteral("rdp_port"),
            QStringLiteral("hostname")};
        QStringList messages;
        for (const QString &key : preferredKeys) {
            const QString fieldMessage =
                fields.value(key).toString().trimmed();
            if (!fieldMessage.isEmpty() && !messages.contains(fieldMessage)) {
                messages.append(fieldMessage);
            }
        }
        for (auto it = fields.begin(); it != fields.end(); ++it) {
            const QString fieldMessage = it.value().toString().trimmed();
            if (!fieldMessage.isEmpty() && !messages.contains(fieldMessage)) {
                messages.append(fieldMessage);
            }
        }
        if (!messages.isEmpty()) {
            return messages.join(QLatin1Char(' '));
        }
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
