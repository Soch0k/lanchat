package com.lanchat.android.service

import android.app.NotificationChannel
import android.app.NotificationManager
import android.content.Context
import com.lanchat.android.R

object NotificationChannels {
    const val SERVICE = "service"
    const val MESSAGES = "messages"
    const val TASKS = "tasks"

    fun ensureCreated(context: Context) {
        val manager = context.getSystemService(NotificationManager::class.java) ?: return

        val service = NotificationChannel(
            SERVICE,
            context.getString(R.string.channel_service),
            NotificationManager.IMPORTANCE_LOW,
        ).apply {
            description = context.getString(R.string.channel_service_desc)
            setShowBadge(false)
        }

        val messages = NotificationChannel(
            MESSAGES,
            context.getString(R.string.channel_messages),
            NotificationManager.IMPORTANCE_DEFAULT,
        ).apply {
            description = context.getString(R.string.channel_messages_desc)
            setShowBadge(true)
        }

        val tasks = NotificationChannel(
            TASKS,
            context.getString(R.string.channel_tasks),
            NotificationManager.IMPORTANCE_HIGH,
        ).apply {
            description = context.getString(R.string.channel_tasks_desc)
            enableVibration(true)
            setShowBadge(true)
        }

        manager.createNotificationChannels(listOf(service, messages, tasks))
    }
}
