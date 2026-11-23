package com.lanchat.android.service

import android.content.Context
import android.util.Log
import androidx.work.Constraints
import androidx.work.CoroutineWorker
import androidx.work.ExistingPeriodicWorkPolicy
import androidx.work.NetworkType
import androidx.work.PeriodicWorkRequestBuilder
import androidx.work.WorkManager
import androidx.work.WorkerParameters
import com.lanchat.android.data.ApiClient
import com.lanchat.android.data.PairingStore
import com.lanchat.android.net.LanNetwork
import kotlinx.coroutines.CancellationException
import java.util.concurrent.TimeUnit

/**
 * Фолбэк, если OEM/Android убили FGS. Раз в 15 минут (минимум WorkManager)
 * проверяет доступность сервера по Wi-Fi/LAN.
 *
 * TODO: заменить health-проверку на GET /sync?since_seq=... + Room-кэш и
 * уведомления о новых событиях. Это не real-time: при убитом приложении
 * сообщения могут прийти с задержкой до 15 минут.
 */
class ChatSyncWorker(
    appContext: Context,
    workerParams: WorkerParameters,
) : CoroutineWorker(appContext, workerParams) {

    override suspend fun doWork(): Result {
        val snapshot = try {
            PairingStore(applicationContext).snapshot()
        } catch (e: Exception) {
            Log.w(TAG, "Не удалось прочитать настройки", e)
            return Result.retry()
        }

        val server = snapshot.server ?: return Result.success()
        val session = snapshot.session ?: return Result.success()
        if (!LanNetwork.isAvailable(applicationContext)) return Result.retry()

        return try {
            ApiClient(server, session.accessToken).health()
            Result.success()
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            Log.w(TAG, "Фоновая проверка не удалась: ${e.message}")
            if (runAttemptCount < 3) Result.retry() else Result.success()
        }
    }

    companion object {
        private const val TAG = "ChatSyncWorker"
        private const val WORK_NAME = "lanchat-background-check"

        fun enqueue(context: Context) {
            val request = PeriodicWorkRequestBuilder<ChatSyncWorker>(15, TimeUnit.MINUTES)
                .setConstraints(
                    Constraints.Builder()
                        .setRequiredNetworkType(NetworkType.UNMETERED)
                        .build(),
                )
                .build()
            WorkManager.getInstance(context).enqueueUniquePeriodicWork(
                WORK_NAME,
                ExistingPeriodicWorkPolicy.KEEP,
                request,
            )
        }

        fun cancel(context: Context) {
            WorkManager.getInstance(context).cancelUniqueWork(WORK_NAME)
        }
    }
}
