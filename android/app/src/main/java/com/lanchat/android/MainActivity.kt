package com.lanchat.android

import android.Manifest
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.runtime.getValue
import androidx.core.content.ContextCompat
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.lanchat.android.ui.AppRoot
import com.lanchat.android.ui.theme.LanChatTheme

class MainActivity : ComponentActivity() {

    private val viewModel: AppViewModel by viewModels()

    private val notificationPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission(),
    ) {
        viewModel.refreshNotifications()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        askForNotificationPermissionIfNeeded()

        setContent {
            LanChatTheme {
                val state by viewModel.uiState.collectAsStateWithLifecycle()
                AppRoot(
                    state = state,
                    onQrScanned = viewModel::onQrScanned,
                    onRetryRedeem = viewModel::retryRedeem,
                    onOpenLogin = viewModel::openLogin,
                    onBackToPairing = viewModel::backToPairing,
                    onLogin = viewModel::login,
                    onLogout = viewModel::logout,
                    onCameraDenied = viewModel::onCameraDenied,
                    onRefreshChats = viewModel::refreshChats,
                    onOpenChat = viewModel::openChat,
                    onCloseChat = viewModel::closeChat,
                    onSendMessage = viewModel::sendMessage,
                    onRetryOutbox = viewModel::retryOutbox,
                    onTogglePin = viewModel::togglePin,
                    onShowNewChat = viewModel::showNewChat,
                    onDismissNewChat = viewModel::hideNewChat,
                    onSelectNewChatUser = viewModel::startDirectChat,
                )
            }
        }
    }

    override fun onResume() {
        super.onResume()
        viewModel.setAppForeground(true)
        viewModel.refreshNotifications()
    }

    override fun onPause() {
        viewModel.setAppForeground(false)
        super.onPause()
    }

    private fun askForNotificationPermissionIfNeeded() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
            ContextCompat.checkSelfPermission(
                this,
                Manifest.permission.POST_NOTIFICATIONS,
            ) != PackageManager.PERMISSION_GRANTED
        ) {
            notificationPermissionLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
        }
    }
}
