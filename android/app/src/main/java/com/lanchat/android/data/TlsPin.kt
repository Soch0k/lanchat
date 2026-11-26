package com.lanchat.android.data

import android.annotation.SuppressLint
import java.security.MessageDigest
import java.security.cert.CertificateException
import java.security.cert.X509Certificate
import javax.net.ssl.X509TrustManager

/**
 * Pin CA или leaf по SHA-256. Системный trust store намеренно не
 * используется: сервер LanChat выдаёт сертификат собственным CA, которого нет
 * в Android. Если закреплён CA (новый QR/ручной ввод), сервер может
 * перевыпускать leaf без поломки входа; если закреплён leaf (старый QR),
 * проверяется именно он.
 *
 * Сервер присылает в TLS-цепочке и leaf, и CA. Дополнительно проверяются
 * сроки и подписи всей цепочки до закреплённого сертификата.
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
                "Отпечаток CA/сертификата сервера не совпал с сохранённым. " +
                    "Получите актуальный отпечаток CA на сервере.",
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
            } else if (pinnedIndex != 0) {
                // Промежуточный сертификат не может быть корнем доверия.
                throw CertificateException(
                    "Закреплённый сертификат не является корневым CA",
                )
            }
            // pinnedIndex == 0 и единственный сертификат: старый leaf-pin,
            // сервер не прислал CA. Доверяем закреплённому leaf.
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
