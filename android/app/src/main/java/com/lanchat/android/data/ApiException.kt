package com.lanchat.android.data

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
    val details: org.json.JSONObject? = null,
) : IOException(message)

/** Человекочитаемые русские сообщения вместо стектрейсов в UI. */
fun Throwable.toUserMessage(): String {
    var current: Throwable? = this
    var depth = 0
    while (current != null && depth < 8) {
        when (val error = current) {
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
