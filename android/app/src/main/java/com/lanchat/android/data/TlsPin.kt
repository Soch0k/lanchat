package com.lanchat.android.data

import android.annotation.SuppressLint
import java.security.MessageDigest
import java.security.cert.CertificateException
import java.security.cert.X509Certificate
import javax.net.ssl.X509TrustManager

/**
 * Pin CA/leaf по SHA-256 отпечатку из QR. Системный trust store намеренно не
 * используется: сервер LanChat выдаёт сертификат собственным CA, которого нет
 * в Android. Дополнительно проверяются сроки и подписи цепочки до закреплённого
 * сертификата.
 *
 * Hostname verification остаётся включённой (OkHttp), поэтому SAN сертификата
 * должен содержать IP/DNS-имя, по которому идёт подключение.
 */
@SuppressLint("CustomX509TrustManager")
class PinnedTrustManager(fingerprint: String) : X509TrustManager {

    private val expectedFingerprint = PairingPayload.normalizeFingerprint(fingerprint)

    override fun checkClientTrusted(chain: Array<out X509Certificate>?, authType: String?) {
        throw CertificateException("Клиентские сертификаты не используются")
    }

    override fun checkServerTrusted(chain: Array<out X509Certificate>?, authType: String?) {
        val certificates = chain ?: throw CertificateException("Сервер не прислал сертификат")
        if (certificates.isEmpty()) throw CertificateException("Сервер не прислал сертификат")

        val pinnedIndex = certificates.indexOfFirst {
            sha256Hex(it.encoded) == expectedFingerprint
        }
        if (pinnedIndex < 0) {
            throw CertificateException(
                "Отпечаток сертификата сервера не совпал с отпечатком из QR-кода",
            )
        }

        certificates.forEach { it.checkValidity() }

        // Проверяем подпись каждого сертификата цепочки своим издателем.
        for (index in 0 until pinnedIndex) {
            certificates[index].verify(certificates[index + 1].publicKey)
        }
        if (pinnedIndex < certificates.lastIndex) {
            certificates[pinnedIndex].verify(certificates[pinnedIndex + 1].publicKey)
        } else {
            val pinned = certificates[pinnedIndex]
            if (pinned.subjectX500Principal == pinned.issuerX500Principal) {
                pinned.verify(pinned.publicKey)
            }
        }
    }

    override fun getAcceptedIssuers(): Array<X509Certificate> = emptyArray()

    private fun sha256Hex(bytes: ByteArray): String {
        val digest = MessageDigest.getInstance("SHA-256").digest(bytes)
        val hex = "0123456789abcdef"
        return buildString(digest.size * 2) {
            digest.forEach { byte ->
                val value = byte.toInt() and 0xFF
                append(hex[value ushr 4])
                append(hex[value and 0x0F])
            }
        }
    }
}
