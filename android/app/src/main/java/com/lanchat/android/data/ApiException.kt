package com.lanchat.android.data

import org.json.JSONObject
import java.io.IOException
import java.net.ConnectException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.security.cert.CertificateException
import javax.net.ssl.SSLException
import javax.net.ssl.SSLPeerUnverifiedException

class ApiException(
    val httpCode: Int,
    val code: String,
    override val message: String,
    val details: JSONObject? = null,
    /** Значение Retry-After в секундах, если сервер его прислал. */
    val retryAfterSeconds: Int? = null,
) : IOException(message)

/** Локальная файловая ошибка (SAF/кэш), а не ответ сервера. */
class FileOperationException(message: String) : IOException(message)

/**
 * Разбор тела ошибки OpenAPI `{code,message,details,request_id}`.
 * Вынесен отдельно, чтобы unit-тестами проверить 507 QUOTA_EXCEEDED,
 * 507 DISK_FULL и 503 CLEANUP_IN_PROGRESS без реального сервера.
 */
internal fun parseApiError(
    httpCode: Int,
    text: String,
    retryAfterHeader: String? = null,
): ApiException {
    val json = runCatching { JSONObject(text) }.getOrNull()
    val code = json?.optString("code")?.takeIf { it.isNotBlank() } ?: "HTTP_$httpCode"
    val message = json?.optString("message")?.takeIf { it.isNotBlank() }
        ?: when (httpCode) {
            401 -> "Требуется авторизация"
            403 -> "Доступ запрещён"
            404 -> "Сервер не найден"
            409 -> "Конфликт данных"
            410 -> "Файл удалён"
            413 -> "Файл или чанк слишком большой"
            429 -> "Слишком много запросов"
            503 -> "Сервер временно недоступен"
            507 -> "На сервере недостаточно места"
            else -> "Ошибка сервера ($httpCode)"
        }
    return ApiException(
        httpCode = httpCode,
        code = code,
        message = message,
        details = json?.optJSONObject("details"),
        retryAfterSeconds = retryAfterHeader?.trim()?.toIntOrNull(),
    )
}

/** Человекочитаемые русские сообщения вместо стектрейсов в UI. */
fun Throwable.toUserMessage(): String {
    var current: Throwable? = this
    var depth = 0
    while (current != null && depth < 8) {
        when (val error = current) {
            is SessionRejectedException -> return error.message ?: "Сессия истекла. Войдите заново"
            is FileOperationException -> return error.message ?: "Ошибка работы с файлом"
            is PairingFormatException -> return error.message ?: "Некорректный QR-код"
            is ApiException -> return when (error.code) {
                "AUTH_INVALID" -> "Неверные учётные данные или истёк срок действия QR-кода"
                "AUTH_EXPIRED" -> "Сессия истекла. Войдите заново"
                "PASSWORD_CHANGE_REQUIRED" -> "На сервере требуется сменить пароль"
                "PAIRING_INVALID" -> "QR-код не распознан. Отсканируйте новый"
                "PAIRING_ALREADY_REDEEMED" -> "Этот QR-код уже использован. Отсканируйте новый"
                "PAIRING_EXPIRED" -> "Срок действия QR-кода истёк. Отсканируйте новый"
                "USER_DISABLED" -> "Учётная запись отключена администратором"
                "FORBIDDEN" -> "Недостаточно прав"
                "NOT_FOUND" -> "Объект не найден на сервере"
                "CONFLICT" -> "Конфликт данных на сервере"
                "IDEMPOTENCY_MISMATCH" -> "Сообщение уже отправлено с другим содержимым"
                "PIN_LIMIT_REACHED" -> "Можно закрепить не более 20 чатов"
                "SNAPSHOT_REQUIRED" -> "Требуется полная синхронизация"
                "FILE_TOO_LARGE" -> {
                    val max = error.details?.optLong("max_file_bytes", 0) ?: 0
                    if (max > 0) {
                        "Файл больше лимита сервера (${formatFileSize(max)})"
                    } else {
                        "Файл больше лимита сервера"
                    }
                }
                "CHUNK_TOO_LARGE" -> "Чанк загрузки больше заявленного размера файла"
                "QUOTA_EXCEEDED" -> {
                    val used = error.details?.optLong("used_bytes", 0) ?: 0
                    val quota = error.details?.optLong("quota_effective", 0) ?: 0
                    if (used > 0 && quota > 0) {
                        "Недостаточно места в квоте сервера (507): занято " +
                            "${formatFileSize(used)} из ${formatFileSize(quota)}. " +
                            "Удалите старые файлы или освободите место"
                    } else {
                        "Недостаточно места в квоте сервера (507). " +
                            "Освободите место или удалите старые файлы"
                    }
                }
                "DISK_FULL" -> "На диске сервера закончилось место (507). Повторите позже"
                "CLEANUP_IN_PROGRESS" -> {
                    val retry = error.retryAfterSeconds
                    if (retry != null && retry > 0) {
                        "Сервер освобождает место (503). Повторите через $retry с"
                    } else {
                        "Сервер освобождает место (503). Повторите через несколько секунд"
                    }
                }
                "UPLOAD_EXPIRED" -> "Сессия загрузки истекла. Начните загрузку заново"
                "UPLOAD_INCOMPLETE" -> "Загружены не все байты. Повторите загрузку"
                "OFFSET_MISMATCH" -> "Обрыв загрузки. Продолжим с последнего принятого байта"
                "GONE" -> "Файл удалён автоочисткой или автором"
                "TASK_ASSIGNEE_DISABLED" -> "Исполнитель отключён администратором"
                "TASK_ASSIGNEE_CONTEXT_MISMATCH" ->
                    "Исполнитель не соответствует чату или сообщению"
                "TASK_PRIORITY_DATE_CONFLICT" ->
                    "Для «Срочно» и «Обычное» дата запрещена, для «К сроку» — обязательна"
                "TASK_DUE_DATE_IN_PAST" -> "Дата срока не может быть в прошлом"
                "TASK_INVALID_TRANSITION" -> "Этот переход статуса недопустим"
                "TASK_GONE" -> "Задание удалено или недоступно"
                "VALIDATION" -> error.message.ifBlank { "Сервер отклонил данные" }
                "RATE_LIMITED" -> "Слишком много попыток. Подождите и повторите"
                "VERSION_UNSUPPORTED" -> "Версия приложения не поддерживается сервером"
                else -> error.message.ifBlank { "Ошибка сервера (${error.httpCode})" }
            }
            is SSLPeerUnverifiedException, is CertificateException ->
                return "Сертификат сервера не совпал с отпечатком из QR-кода. Проверьте адрес и отпечаток"
            is SSLException -> {
                if (error.cause is CertificateException) {
                    return "Сертификат сервера не прошёл проверку pinning"
                }
                return "Ошибка защищённого соединения: ${error.message ?: "TLS"}"
            }
            is UnknownHostException -> return "Сервер не найден. Проверьте Wi-Fi и адрес сервера"
            is ConnectException -> return "Не удалось подключиться к серверу. Проверьте Wi-Fi/LAN и порт"
            is SocketTimeoutException -> return "Сервер не отвечает. Проверьте Wi-Fi/LAN"
            is IOException -> return "Сетевая ошибка: ${error.message ?: "нет связи с сервером"}"
            is IllegalArgumentException -> return error.message ?: "Неверные входные данные"
        }
        current = current.cause
        depth++
    }
    return "Неизвестная ошибка: ${message ?: javaClass.simpleName}"
}
