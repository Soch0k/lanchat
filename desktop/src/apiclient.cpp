#include "apiclient.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QSysInfo>
#include <QtGlobal>

namespace {

QString apiPath(const QString &suffix)
{
    return QStringLiteral("/api/v1") + suffix;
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
    QUrl url(m_baseUrl);
    QString basePath = url.path();
    while (basePath.endsWith(QLatin1Char('/'))) {
        basePath.chop(1);
    }
    url.setPath(basePath + path);
    return url;
}

QNetworkRequest ApiClient::buildRequest(const QString &path, bool authenticated) const
{
    QNetworkRequest request(endpointUrl(path));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("LanChatModern/%1 (Qt %2)")
                          .arg(QCoreApplication::applicationVersion(),
                               QString::fromLatin1(qVersion())));
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("X-Protocol-Version", "2");
    request.setRawHeader("X-Client-Version", QCoreApplication::applicationVersion().toUtf8());
    request.setTransferTimeout(m_timeoutMs);

    if (authenticated && !m_accessToken.isEmpty()) {
        request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());
    }
    return request;
}

void ApiClient::send(QNetworkReply *reply, const QString &operation)
{
    connect(reply, &QNetworkReply::finished, this, [this, reply, operation]() {
        handleReply(reply, operation);
    });
}

void ApiClient::checkHealth()
{
    if (m_baseUrl.isEmpty()) {
        emit requestFailed(QStringLiteral("health"), QStringLiteral("Адрес сервера не задан."));
        return;
    }

    QNetworkReply *reply = m_manager->get(buildRequest(apiPath(QStringLiteral("/health")), false));
    send(reply, QStringLiteral("health"));
}

void ApiClient::login(const QString &username, const QString &password)
{
    if (m_baseUrl.isEmpty()) {
        emit requestFailed(QStringLiteral("login"), QStringLiteral("Адрес сервера не задан."));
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

    payload.insert(QStringLiteral("app_version"), QCoreApplication::applicationVersion());

    const QByteArray body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    QNetworkReply *reply = m_manager->post(
        buildRequest(apiPath(QStringLiteral("/auth/login")), false), body);
    send(reply, QStringLiteral("login"));
}

void ApiClient::fetchMe()
{
    if (m_accessToken.isEmpty()) {
        emit requestFailed(QStringLiteral("me"),
                           QStringLiteral("Нет активной сессии. Войдите заново."));
        return;
    }

    QNetworkReply *reply = m_manager->get(buildRequest(apiPath(QStringLiteral("/me")), true));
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

void ApiClient::clearSession()
{
    m_accessToken.clear();
    m_refreshToken.clear();
}

bool ApiClient::hasSession() const
{
    return !m_accessToken.isEmpty();
}

void ApiClient::handleReply(QNetworkReply *reply, const QString &operation)
{
    const QByteArray body = reply->readAll();
    const int httpStatus =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError networkError = reply->error();
    reply->deleteLater();

    if (httpStatus >= 400) {
        emit requestFailed(operation, serverErrorMessage(httpStatus, body));
        return;
    }
    if (networkError != QNetworkReply::NoError) {
        emit requestFailed(operation, networkErrorMessage(networkError));
        return;
    }

    if (operation == QStringLiteral("logout")) {
        emit logoutSucceeded();
        return;
    }

    if (body.trimmed().isEmpty()) {
        if (operation == QStringLiteral("health")) {
            emit healthSucceeded(QJsonObject());
            return;
        }
        emit requestFailed(operation, QStringLiteral("Сервер вернул пустой ответ."));
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        emit requestFailed(operation,
                           QStringLiteral("Некорректный ответ сервера: ожидался JSON-объект."));
        return;
    }

    const QJsonObject object = document.object();

    if (operation == QStringLiteral("health")) {
        emit healthSucceeded(object);
        return;
    }

    if (operation == QStringLiteral("login")) {
        const QString token = object.value(QStringLiteral("access_token")).toString();
        if (token.isEmpty()) {
            emit requestFailed(QStringLiteral("login"),
                               QStringLiteral("Сервер не вернул токен доступа."));
            return;
        }

        m_accessToken = token;
        m_refreshToken = object.value(QStringLiteral("refresh_token")).toString();
        emit loginSucceeded(object.value(QStringLiteral("user")).toObject(),
                            object.value(QStringLiteral("server")).toObject());
        return;
    }

    if (operation == QStringLiteral("me")) {
        const QJsonObject user = object.value(QStringLiteral("user")).isObject()
            ? object.value(QStringLiteral("user")).toObject()
            : object;
        emit meReceived(user);
    }
}

QString ApiClient::serverErrorMessage(int httpStatus, const QByteArray &body)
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
