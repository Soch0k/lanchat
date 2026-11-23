package com.lanchat.android.service

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.util.Log
import com.lanchat.android.data.PairingStore
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch

/**
 * Автозапуск после перезагрузки/обновления APK.
 *
 * На Android 12+ старт FGS из BOOT_COMPLETED может быть запрещён, на Android 15+
 * часть типов FGS ограничена. Здесь specialUse; ошибка перехватывается
 * ServiceController и превращается в WorkManager-фолбэк.
 */
class BootReceiver : BroadcastReceiver() {

    override fun onReceive(context: Context, intent: Intent) {
        val action = intent.action
        if (action != Intent.ACTION_BOOT_COMPLETED && action != Intent.ACTION_MY_PACKAGE_REPLACED) {
            return
        }

        val appContext = context.applicationContext
        val pendingResult = goAsync()
        CoroutineScope(Dispatchers.IO).launch {
            try {
                val snapshot = PairingStore(appContext).snapshot()
                if (snapshot.session != null) {
                    ServiceController.start(appContext)
                }
            } catch (e: Exception) {
                Log.w(TAG, "Не удалось обработать автозапуск", e)
                ChatSyncWorker.enqueue(appContext)
            } finally {
                pendingResult.finish()
            }
        }
    }

    private companion object {
        const val TAG = "BootReceiver"
    }
}
