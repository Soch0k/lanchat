package com.lanchat.android.data

import org.json.JSONObject
import java.net.URLEncoder
import java.util.Locale

/**
 * Ответ публичного `GET /api/v1/client/update?platform=android&version=…`.
 *
 * Сервер отдаёт `download_url` относительным путём (`/api/v1/client/update/
 * file/android`), поэтому клиент приводит его к абсолютному HTTPS-адресу
 * своего сервера. Никаких внешних CDN и телеметрии.
 */
data class ClientUpdateDto(
    val updateAvailable: Boolean = false,
    val latestVersion: String = "",
    val downloadUrl: String = "",
    val sha256: String? = null,
    val mandatory: Boolean = false,
    val notes: String = "",
)

object UpdateProtocol {

    const val PLATFORM_ANDROID = "android"
    private const val CHECK_PATH = "/api/v1/client/update"

    /** Разбор ответа; пустое тело 204 означает «обновлений нет». */
    fun parse(json: JSONObject): ClientUpdateDto {
        val latest = json.optString("latest_version").trim()
        val available = json.optBoolean("update_available", false) && latest.isNotBlank()
        return ClientUpdateDto(
            updateAvailable = available,
            latestVersion = latest,
            downloadUrl = json.optString("download_url").trim(),
            sha256 = normalizeSha256(json.optString("sha256")),
            mandatory = json.optBoolean("mandatory", false),
            notes = json.optString("notes").trim(),
        )
    }

    /** Абсолютный URL проверки обновления для `ApiClient.checkForUpdate`. */
    fun updateCheckUrl(originUrl: String, version: String): String {
        val origin = normalizedOrigin(originUrl)
            ?: throw IllegalArgumentException("Некорректный адрес сервера для проверки обновлений")
        val encoded = URLEncoder.encode(version.trim(), "UTF-8")
        return "$origin$CHECK_PATH?platform=$PLATFORM_ANDROID&version=$encoded"
    }

    /**
     * Приводит `download_url` к абсолютному HTTPS-адресу. HTTP, `javascript:`
     * и прочие схемы отклоняются: APK нельзя скачивать по незащищённому каналу.
     */
    fun resolveDownloadUrl(originUrl: String, raw: String): String? {
        val value = raw.trim()
        if (value.isEmpty()) return null
        if (value.startsWith("https://", ignoreCase = true)) return value
        if (value.startsWith("//")) {
            val withoutScheme = value.removePrefix("//")
            if (withoutScheme.isBlank()) return null
            return "https://$withoutScheme"
        }
        // Любая другая схема (javascript:, file:, content:, data:) недопустима.
        if (Regex("^[A-Za-z][A-Za-z0-9+.-]*:").containsMatchIn(value)) return null
        if (value.contains("://")) return null
        val origin = normalizedOrigin(originUrl) ?: return null
        return if (value.startsWith('/')) "$origin$value" else "$origin/$value"
    }

    /** Имя файла для внутреннего каталога обновлений: без путей и спецсимволов. */
    fun safeApkFileName(version: String): String {
        val cleaned = version.trim()
            .replace(Regex("[^0-9A-Za-z._-]"), "_")
            .trim('_', '.')
            .take(64)
            .ifBlank { "latest" }
        return "LanChat-$cleaned.apk"
    }

    fun normalizeSha256(raw: String): String? {
        var value = raw.trim().lowercase(Locale.US)
        if (value.startsWith("sha256:")) value = value.removePrefix("sha256:")
        value = value.replace(":", "").replace(" ", "")
        return value.takeIf { it.isNotBlank() }
    }

    private fun normalizedOrigin(originUrl: String): String? {
        val value = originUrl.trim().trimEnd('/')
        return value.takeIf { it.startsWith("https://", ignoreCase = true) }
    }
}
