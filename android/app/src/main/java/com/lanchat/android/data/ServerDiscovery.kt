package com.lanchat.android.data

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import okhttp3.OkHttpClient
import okhttp3.Request
import java.io.ByteArrayInputStream
import java.io.IOException
import java.security.MessageDigest
import java.security.SecureRandom
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import java.util.concurrent.TimeUnit
import javax.net.ssl.SSLContext
import javax.net.ssl.TrustManager
import javax.net.ssl.X509TrustManager

/**
 * Первичное получение CA-сертификата по адресу сервера.
 *
 * Это единственное место, где TLS-проверка временно отключена: у нового
 * пользователя ещё нет ни CA, ни fingerprint. Приложение скачивает
 * `/api/v1/server/ca`, считает SHA-256 и показывает его пользователю. После
 * подтверждения все обычные запросы идут через PinnedTrustManager.
 *
 * Пользователь обязан сверить отпечаток с сервером (его печатает
 * `start-server.sh`). Это TOFU-шаг, а не постоянная работа без проверки TLS.
 */
object ServerDiscovery {

    private val trustAll = object : X509TrustManager {
        override fun checkClientTrusted(chain: Array<out X509Certificate>?, authType: String?) = Unit

        override fun checkServerTrusted(chain: Array<out X509Certificate>?, authType: String?) = Unit

        override fun getAcceptedIssuers(): Array<X509Certificate> = emptyArray()
    }

    private val client: OkHttpClient by lazy {
        val context = SSLContext.getInstance("TLS").apply {
            init(null, arrayOf<TrustManager>(trustAll), SecureRandom())
        }
        OkHttpClient.Builder()
            .connectTimeout(10, TimeUnit.SECONDS)
            .readTimeout(20, TimeUnit.SECONDS)
            .sslSocketFactory(context.socketFactory, trustAll)
            .hostnameVerifier { _, _ -> true }
            .build()
    }

    suspend fun caFingerprint(serverInput: String): String = withContext(Dispatchers.IO) {
        val (host, port) = ServerConfig.parseAddress(serverInput)
        val base = "https://${ServerConfig.hostForUrl(host)}:$port"
        val request = Request.Builder()
            .url("$base/api/v1/server/ca")
            .get()
            .build()

        client.newCall(request).execute().use { response ->
            if (!response.isSuccessful) {
                throw IOException("Сервер вернул HTTP ${response.code} при получении CA")
            }
            val body = response.body?.bytes()
                ?: throw IOException("Сервер вернул пустой CA")
            val certificate = try {
                CertificateFactory.getInstance("X.509")
                    .generateCertificate(ByteArrayInputStream(body)) as X509Certificate
            } catch (e: Exception) {
                throw IOException("Не удалось прочитать CA-сертификат сервера", e)
            }
            sha256Hex(certificate.encoded)
        }
    }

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
