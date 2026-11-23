package com.lanchat.android.service

import android.content.Context
import android.content.Intent
import android.util.Log
import androidx.core.content.ContextCompat

/** Единая точка запуска/остановки FGS и WorkManager-фолбэка. */
object ServiceController {

    private const val TAG = "ServiceController"

    fun start(context: Context) {
        val appContext = context.applicationContext
        val intent = Intent(appContext, ChatService::class.java)
            .setAction(ChatService.ACTION_START)
        try {
            ContextCompat.startForegroundService(appContext, intent)
            ChatSyncWorker.enqueue(appContext)
        } catch (e: Exception) {
            // Android 12+ запрещает старт FGS из фона; Android 14+ — при
            // неподходящем типе. Не роняем приложение: остаётся WorkManager-фолбэк.
            Log.w(TAG, "Не удалось запустить foreground service", e)
            ChatSyncWorker.enqueue(appContext)
        }
    }

    fun stop(context: Context) {
        val appContext = context.applicationContext
        ChatSyncWorker.cancel(appContext)
        val intent = Intent(appContext, ChatService::class.java)
        appContext.stopService(intent)
    }
}
