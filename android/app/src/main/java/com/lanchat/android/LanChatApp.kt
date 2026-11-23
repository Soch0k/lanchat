package com.lanchat.android

import android.app.Application
import com.lanchat.android.service.NotificationChannels

class LanChatApp : Application() {
    override fun onCreate() {
        super.onCreate()
        NotificationChannels.ensureCreated(this)
    }
}
