#include "apiclient.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
#include <QHostInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QSsl>
#include <QSslConfiguration>
#include <QSysInfo>
#include <QVariant>

namespace {

QString networkErrorMessage(QNetworkReply::NetworkError error)
{
    switch (error) {
    case QNetworkReply::ConnectionRefusedError:
        return QStringLiteral("Сервер отклонил подключение. Проверьте адрес и порт.");
    case QNetworkReply::RemoteHostClosedError:
        return QStringLiteral("Сервер неожиданно закрыл соединение. Повторите попытку.");
    case QNetworkReply::HostNotFoundError:
        return QStringLiteral("Сервер не найден. Проверьте имя или IP-адрес.");
    case QNetworkReply::TimeoutError:
        return QStringLiteral("Сервер не ответил вовремя. Проверьте сеть и повторите попытку.");
    case QNetworkReply::SslHandshakeFailedError:
        return QStringLiteral("Не удалось установить защищённое соединение (TLS). "
                              "Проверьте сертификат сервера и обновления Windows.");
    case QNetworkReply::OperationCanceledError:
        return QStringLiteral("Запрос прерван или сервер не ответил вовремя.");
    case QNetworkReply::TemporaryNetworkFailureError:
    case QNetworkReply::NetworkSessionFailedError:
        return QStringLiteral("Соединение с локальной сетью прервано. Проверьте кабель или Wi-Fi.");
    default:
        return QString();
    }
}

QString deviceName()
{
    QString name = QSysInfo::machineHostName().trimmed();
    if (name.isEmpty())
        name = QHostInfo::localHostName().trimmed();
    if (name.isEmpty())
        name = QStringLiteral("Windows 7");
    return name;
}

} // namespace

ApiClient::ApiClient(QObject *parent)
    : QObject(parent)
    , m_network(new QNetworkAccessManager(this))
    , m_loginInFlight(false)
{
    loadTlsSettings();
}

QUrl ApiClient::normalizeBaseUrl(const QString &input, QString *errorMessage)
{
    const auto fail = [errorMessage](const QString &text) {
        if (errorMessage)
            *errorMessage = text;
        return QUrl();
    };

    QString value = input.trimmed();
    if (value.isEmpty())
        return fail(QStringLiteral("Введите адрес сервера, например https://lanchat.local:8443."));

    if (!value.contains(QStringLiteral("://")))
        value.prepend(QStringLiteral("https://"));

    const QUrl url(value, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty())
        return fail(QStringLiteral("Не удалось разобрать адрес. Укажите host:port или https://host:port."));
    if (url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0)
        return fail(QStringLiteral("Разрешено только HTTPS-подключение."));
    if (!url.userInfo().isEmpty())
        return fail(QStringLiteral("Адрес не должен содержать логин или пароль."));

    QUrl result = url;
    QString path = result.path();
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    if (!path.endsWith(QStringLiteral("/api/v1")))
        path += QStringLiteral("/api/v1");
    if (path.isEmpty())
        path = QStringLiteral("/api/v1");
    result.setPath(path);
    result.setQuery(QString());
    result.setFragment(QString());
    if (result.port() < 0)
        result.setPort(8443);
    return result;
}

void ApiClient::login(const QString &serverUrl, const QString &username, const QString &password)
{
    if (m_loginInFlight)
        return;

    QString urlError;
    const QUrl base = normalizeBaseUrl(serverUrl, &urlError);
    if (!base.isValid()) {
        emit loginFailed(urlError);
        return;
    }

    const QString loginName = username.trimmed();
    if (loginName.isEmpty()) {
        emit loginFailed(QStringLiteral("Введите имя пользователя."));
        return;
    }
    if (password.isEmpty()) {
        emit loginFailed(QStringLiteral("Введите пароль."));
        return;
    }

    m_baseUrl = base;
    m_accessToken.clear();
    m_refreshToken.clear();
    m_user = QJsonObject();
    m_server = QJsonObject();

    QJsonObject payload;
    payload.insert(QStringLiteral("username"), loginName);
    payload.insert(QStringLiteral("password"), password);
    payload.insert(QStringLiteral("device_name"), deviceName());
    payload.insert(QStringLiteral("platform"), QStringLiteral("windows"));
    payload.insert(QStringLiteral("app_version"), QCoreApplication::applicationVersion());

    QNetworkRequest request = makeRequest(QStringLiteral("/auth/login"));
    applyTls(request);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));

    QNetworkReply *reply = m_network->post(
                request,
                QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_loginInFlight = true;

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        m_loginInFlight = false;

        QString failure;
        if (!checkReply(reply, &failure)) {
            emit loginFailed(failure);
            reply->deleteLater();
            return;
        }

        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(reply->readAll(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            emit loginFailed(QStringLiteral("Сервер вернул некорректный ответ."));
            reply->deleteLater();
            return;
        }

        const QJsonObject object = document.object();
        const QString accessToken = object.value(QStringLiteral("access_token")).toString();
        if (accessToken.isEmpty()) {
            emit loginFailed(QStringLiteral("В ответе сервера отсутствует токен доступа."));
            reply->deleteLater();
            return;
        }

        m_accessToken = accessToken;
        m_refreshToken = object.value(QStringLiteral("refresh_token")).toString();
        m_user = object.value(QStringLiteral("user")).toObject();
        m_server = object.value(QStringLiteral("server")).toObject();

        reply->deleteLater();
        emit loginSucceeded(m_user, m_server);
    });
}

void ApiClient::fetchChats()
{
    if (!isAuthenticated()) {
        emit chatsFailed(QStringLiteral("Нет активной сессии. Войдите в систему."));
        return;
    }

    QNetworkRequest request = makeRequest(QStringLiteral("/chats"));
    applyTls(request);

    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        QString failure;
        if (!checkReply(reply, &failure)) {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            reply->deleteLater();
            if (status == 401)
                emit authenticationLost(failure);
            else
                emit chatsFailed(failure);
            return;
        }

        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(reply->readAll(), &parseError);
        if (parseError.error != QJsonParseError::NoError) {
            emit chatsFailed(QStringLiteral("Сервер вернул некорректный список чатов."));
            reply->deleteLater();
            return;
        }

        QJsonArray chats;
        if (document.isArray()) {
            chats = document.array();
        } else if (document.isObject()) {
            const QJsonObject object = document.object();
            chats = object.value(QStringLiteral("items")).toArray();
            if (chats.isEmpty())
                chats = object.value(QStringLiteral("chats")).toArray();
        } else {
            emit chatsFailed(QStringLiteral("Сервер вернул некорректный список чатов."));
            reply->deleteLater();
            return;
        }

        reply->deleteLater();
        emit chatsReceived(chats);
    });
}

void ApiClient::logout()
{
    // Best-effort revocation. The UI must not wait for the network on exit.
    if (!m_accessToken.isEmpty() && m_baseUrl.isValid()) {
        QNetworkRequest request = makeRequest(QStringLiteral("/auth/logout"));
        applyTls(request);
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));

        QJsonObject payload;
        if (!m_refreshToken.isEmpty())
            payload.insert(QStringLiteral("refresh_token"), m_refreshToken);

        QNetworkReply *reply = m_network->post(
                    request,
                    QJsonDocument(payload).toJson(QJsonDocument::Compact));
        connect(reply, &QNetworkReply::finished, reply, &QNetworkReply::deleteLater);
    }

    m_accessToken.clear();
    m_refreshToken.clear();
    m_user = QJsonObject();
    m_server = QJsonObject();
}

bool ApiClient::isAuthenticated() const
{
    return !m_accessToken.isEmpty();
}

QUrl ApiClient::baseUrl() const
{
    return m_baseUrl;
}

QJsonObject ApiClient::currentUser() const
{
    return m_user;
}

QJsonObject ApiClient::serverInfo() const
{
    return m_server;
}

QNetworkRequest ApiClient::makeRequest(const QString &path) const
{
    QUrl url = m_baseUrl;
    QString basePath = url.path();
    while (basePath.endsWith(QLatin1Char('/')))
        basePath.chop(1);
    url.setPath(basePath + path);

    QNetworkRequest request(url);
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("X-Client-Version", QCoreApplication::applicationVersion().toUtf8());
    request.setRawHeader("X-Protocol-Version", "2");
    request.setRawHeader("User-Agent",
                         QStringLiteral("LanChat-Win7/%1 (Qt %2)")
                         .arg(QCoreApplication::applicationVersion(), QString::fromLatin1(qVersion()))
                         .toUtf8());
    if (!m_accessToken.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::SameOriginRedirectPolicy);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(20000);
#endif
    return request;
}

void ApiClient::applyTls(QNetworkRequest &request) const
{
    QSslConfiguration configuration = QSslConfiguration::defaultConfiguration();
    configuration.setProtocol(QSsl::TlsV1_2OrLater);

    // With a private CA, trust only the certificates supplied by the
    // administrator. This keeps the corporate LAN independent of public CAs
    // and makes a CA fingerprint a real trust anchor.
    if (!m_caCertificates.isEmpty()) {
        QList<QSslCertificate> authorities = m_caCertificates;
        if (!m_pinnedFingerprint.isEmpty()) {
            QList<QSslCertificate> pinnedAuthorities;
            for (const QSslCertificate &certificate : m_caCertificates) {
                if (certificate.digest(QCryptographicHash::Sha256).toHex()
                        == m_pinnedFingerprint) {
                    pinnedAuthorities.append(certificate);
                }
            }
            if (!pinnedAuthorities.isEmpty())
                authorities = pinnedAuthorities;
        }
        configuration.setCaCertificates(authorities);
    }

    request.setSslConfiguration(configuration);
}

bool ApiClient::checkReply(QNetworkReply *reply, QString *errorMessage) const
{
    if (reply->error() != QNetworkReply::NoError) {
        if (errorMessage)
            *errorMessage = replyErrorMessage(reply);
        return false;
    }
    if (!verifyPinnedChain(reply)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                        "Отпечаток TLS-сертификата сервера не совпадает с ожидаемым. "
                        "Соединение отклонено.");
        }
        return false;
    }
    return true;
}

bool ApiClient::verifyPinnedChain(QNetworkReply *reply) const
{
    if (m_pinnedFingerprint.isEmpty())
        return true;

    // If the pinned fingerprint belongs to a configured CA, normal Qt chain
    // validation is sufficient: the trust anchor is exactly the pinned CA.
    for (const QSslCertificate &certificate : m_caCertificates) {
        if (certificate.digest(QCryptographicHash::Sha256).toHex() == m_pinnedFingerprint)
            return true;
    }

    QList<QSslCertificate> chain = reply->sslConfiguration().peerCertificateChain();
    const QSslCertificate peer = reply->sslConfiguration().peerCertificate();
    if (!peer.isNull() && !chain.contains(peer))
        chain.append(peer);

    for (const QSslCertificate &certificate : chain) {
        if (certificate.digest(QCryptographicHash::Sha256).toHex() == m_pinnedFingerprint)
            return true;
    }
    return false;
}

bool ApiClient::loadCaCertificateFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "Не удалось открыть CA-сертификат:" << path;
        return false;
    }

    const QByteArray data = file.readAll();
    QList<QSslCertificate> certificates = QSslCertificate::fromData(data, QSsl::Pem);
    if (certificates.isEmpty())
        certificates = QSslCertificate::fromData(data, QSsl::Der);
    if (certificates.isEmpty()) {
        qWarning() << "Файл не содержит сертификатов:" << path;
        return false;
    }

    m_caCertificates = certificates;
    return true;
}

void ApiClient::loadTlsSettings()
{
    QSettings settings;
    const QString caFile = settings.value(QStringLiteral("tls/ca_file")).toString().trimmed();
    if (!caFile.isEmpty() && !loadCaCertificateFile(caFile))
        qWarning() << "CA-сертификат не загружен, используется системное хранилище.";

    const QString rawPin = settings.value(QStringLiteral("tls/fingerprint_sha256")).toString();
    if (rawPin.trimmed().isEmpty())
        return;

    QString compact = rawPin;
    compact.remove(QLatin1Char(':'));
    compact.remove(QLatin1Char(' '));
    compact.remove(QLatin1Char('-'));
    compact.remove(QLatin1Char('\t'));
    if (!isHexFingerprint(compact)) {
        qWarning() << "Некорректный tls/fingerprint_sha256: нужны 64 hex-символа SHA-256.";
        return;
    }
    m_pinnedFingerprint = compact.toLower().toLatin1();
}

bool ApiClient::isHexFingerprint(const QString &value)
{
    if (value.size() != 64)
        return false;
    for (const QChar character : value) {
        const bool digit = character >= QLatin1Char('0') && character <= QLatin1Char('9');
        const bool lower = character >= QLatin1Char('a') && character <= QLatin1Char('f');
        const bool upper = character >= QLatin1Char('A') && character <= QLatin1Char('F');
        if (!digit && !lower && !upper)
            return false;
    }
    return true;
}

QString ApiClient::replyErrorMessage(QNetworkReply *reply)
{
    if (!reply)
        return QStringLiteral("Неизвестная ошибка сети.");

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();

    QString serverMessage;
    QString code;
    QString requestId;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error == QJsonParseError::NoError && document.isObject()) {
        const QJsonObject object = document.object();
        serverMessage = object.value(QStringLiteral("message")).toString().trimmed();
        code = object.value(QStringLiteral("code")).toString().trimmed();
        requestId = object.value(QStringLiteral("request_id")).toString().trimmed();
    }

    QString message;
    if (status == 0) {
        message = networkErrorMessage(reply->error());
        if (message.isEmpty() && reply->error() != QNetworkReply::NoError)
            message = QStringLiteral("Не удалось связаться с сервером: %1").arg(reply->errorString());
    } else if (!serverMessage.isEmpty()) {
        message = serverMessage;
    } else {
        switch (status) {
        case 400:
            message = QStringLiteral("Некорректный запрос.");
            break;
        case 401:
            message = code == QLatin1String("AUTH_INVALID")
                    ? QStringLiteral("Неверное имя пользователя или пароль.")
                    : QStringLiteral("Сессия недействительна. Войдите снова.");
            break;
        case 403:
            message = code == QLatin1String("PASSWORD_CHANGE_REQUIRED")
                    ? QStringLiteral("Требуется смена временного пароля. Обратитесь к администратору.")
                    : QStringLiteral("Доступ запрещён.");
            break;
        case 404:
            message = QStringLiteral("Сервер не найден по указанному адресу или ресурс недоступен.");
            break;
        case 409:
            message = QStringLiteral("Конфликт на сервере. Обновите данные и повторите попытку.");
            break;
        case 413:
            message = QStringLiteral("Слишком большой запрос.");
            break;
        case 422:
            message = QStringLiteral("Сервер отклонил данные запроса.");
            break;
        case 426:
            message = QStringLiteral("Версия клиента не поддерживается сервером. Обратитесь к администратору.");
            break;
        case 429:
            message = QStringLiteral("Слишком много попыток. Подождите и повторите вход.");
            break;
        case 507:
            message = QStringLiteral("На сервере недостаточно места в хранилище.");
            break;
        default:
            if (status >= 500)
                message = QStringLiteral("Внутренняя ошибка сервера. Повторите позже.");
            break;
        }
    }

    if (message.isEmpty()) {
        message = reply->error() != QNetworkReply::NoError
                ? QStringLiteral("Ошибка сети: %1").arg(reply->errorString())
                : QStringLiteral("Сервер вернул неожиданный ответ.");
    }

    if (!code.isEmpty())
        qWarning() << "Ошибка API:" << status << code;
    if (!requestId.isEmpty())
        message += QStringLiteral("\nКод обращения: %1").arg(requestId);
    return message;
}
