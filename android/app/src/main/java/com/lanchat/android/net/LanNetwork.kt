package com.lanchat.android.net

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import kotlinx.coroutines.channels.awaitClose
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.callbackFlow
import kotlinx.coroutines.flow.distinctUntilChanged

/**
 * Сервер LanChat доступен только по Wi-Fi/LAN. Мобильный интернет и платные
 * сети не используются; при отсутствии Wi-Fi/LAN сетевые запросы не делаются.
 *
 * Ограничение: активный VPN скрывает транспорт Wi-Fi и будет считаться
 * «нет LAN». Для корпоративного VPN это нужно будет уточнить отдельно.
 */
object LanNetwork {

    fun isAvailable(context: Context): Boolean {
        val manager = context.applicationContext
            .getSystemService(ConnectivityManager::class.java) ?: return false
        val capabilities = manager.getNetworkCapabilities(manager.activeNetwork) ?: return false
        if (capabilities.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)) return false
        return capabilities.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) ||
            capabilities.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)
    }

    fun observe(context: Context): Flow<Boolean> = callbackFlow {
        val appContext = context.applicationContext
        val manager = appContext.getSystemService(ConnectivityManager::class.java)
        if (manager == null) {
            trySend(false)
            close()
            awaitClose { }
            return@callbackFlow
        }

        val callback = object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(network: Network) {
                trySend(isAvailable(appContext))
            }

            override fun onLost(network: Network) {
                trySend(isAvailable(appContext))
            }

            override fun onCapabilitiesChanged(
                network: Network,
                networkCapabilities: NetworkCapabilities,
            ) {
                trySend(isAvailable(appContext))
            }
        }

        trySend(isAvailable(appContext))
        try {
            manager.registerDefaultNetworkCallback(callback)
        } catch (e: Exception) {
            trySend(false)
            close()
            awaitClose { }
            return@callbackFlow
        }

        awaitClose {
            runCatching { manager.unregisterNetworkCallback(callback) }
        }
    }.distinctUntilChanged()
}
