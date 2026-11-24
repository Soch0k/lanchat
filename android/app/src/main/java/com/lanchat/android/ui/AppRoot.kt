package com.lanchat.android.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.lanchat.android.AppUiState
import com.lanchat.android.R
import com.lanchat.android.Screen

@Composable
fun AppRoot(
    state: AppUiState,
    onQrScanned: (String) -> Unit,
    onRetryRedeem: () -> Unit,
    onOpenLogin: () -> Unit,
    onBackToPairing: () -> Unit,
    onLogin: (String, String, String, String) -> Unit,
    onLogout: () -> Unit,
    onCameraDenied: () -> Unit,
    onRefreshChats: () -> Unit,
    onOpenChat: (String) -> Unit,
    onCloseChat: () -> Unit,
    onSendMessage: (String) -> Unit,
    onRetryOutbox: () -> Unit,
    onTogglePin: (String) -> Unit,
    onShowNewChat: () -> Unit,
    onDismissNewChat: () -> Unit,
    onSelectNewChatUser: (String) -> Unit,
) {
    when (state.screen) {
        Screen.Loading -> LoadingScreen()
        Screen.Pairing -> PairingScreen(
            state = state,
            onQrScanned = onQrScanned,
            onRetryRedeem = onRetryRedeem,
            onOpenLogin = onOpenLogin,
            onCameraDenied = onCameraDenied,
        )

        Screen.Login -> LoginScreen(
            state = state,
            onLogin = onLogin,
            onBackToPairing = onBackToPairing,
        )

        Screen.Chats -> {
            if (state.selectedChat != null) {
                ChatScreen(
                    state = state,
                    onBack = onCloseChat,
                    onSend = onSendMessage,
                    onRetryOutbox = onRetryOutbox,
                )
            } else {
                ChatListScreen(
                    state = state,
                    onLogout = onLogout,
                    onRefresh = onRefreshChats,
                    onOpenChat = onOpenChat,
                    onTogglePin = onTogglePin,
                    onShowNewChat = onShowNewChat,
                    onDismissNewChat = onDismissNewChat,
                    onSelectNewChatUser = onSelectNewChatUser,
                )
            }
        }
    }
}

@Composable
private fun LoadingScreen() {
    Box(
        modifier = Modifier.fillMaxSize(),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            CircularProgressIndicator()
            Text(
                text = stringResource(R.string.loading),
                style = MaterialTheme.typography.bodyMedium,
                modifier = Modifier.padding(top = 4.dp),
            )
        }
    }
}
