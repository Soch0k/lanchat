package com.lanchat.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.Badge
import androidx.compose.material3.BadgedBox
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.Text
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.List
import androidx.compose.material.icons.filled.Email
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.lanchat.android.MainTab
import com.lanchat.android.R

@Composable
fun ErrorBanner(text: String) {
    Card(
        modifier = Modifier.fillMaxWidth(),
        colors = CardDefaults.cardColors(
            containerColor = MaterialTheme.colorScheme.errorContainer,
        ),
    ) {
        Text(
            text = text,
            modifier = Modifier.padding(16.dp),
            color = MaterialTheme.colorScheme.onErrorContainer,
            style = MaterialTheme.typography.bodyMedium,
        )
    }
}

@Composable
fun InfoBanner(text: String) {
    Card(
        modifier = Modifier.fillMaxWidth(),
        colors = CardDefaults.cardColors(
            containerColor = MaterialTheme.colorScheme.secondaryContainer,
        ),
    ) {
        Text(
            text = text,
            modifier = Modifier.padding(16.dp),
            color = MaterialTheme.colorScheme.onSecondaryContainer,
            style = MaterialTheme.typography.bodyMedium,
        )
    }
}

@Composable
fun NetworkStatusRow(available: Boolean) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        Box(
            modifier = Modifier
                .size(8.dp)
                .background(
                    color = if (available) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.error,
                    shape = CircleShape,
                ),
        )
        Spacer(Modifier.width(8.dp))
        Text(
            text = stringResource(
                if (available) R.string.pairing_network_available else R.string.pairing_network_unavailable,
            ),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}

@Composable
fun MainNavigationBar(
    selected: MainTab,
    newTasksCount: Int,
    onSelectChats: () -> Unit,
    onSelectTasks: () -> Unit,
) {
    NavigationBar {
        NavigationBarItem(
            selected = selected == MainTab.Chats,
            onClick = onSelectChats,
            icon = {
                Icon(Icons.Default.Email, contentDescription = null)
            },
            label = { Text(stringResource(R.string.nav_chats)) },
        )
        NavigationBarItem(
            selected = selected == MainTab.Tasks,
            onClick = onSelectTasks,
            icon = {
                if (newTasksCount > 0) {
                    BadgedBox(
                        badge = {
                            Badge {
                                Text(if (newTasksCount > 99) "99+" else newTasksCount.toString())
                            }
                        },
                    ) {
                        Icon(Icons.AutoMirrored.Filled.List, contentDescription = null)
                    }
                } else {
                    Icon(Icons.AutoMirrored.Filled.List, contentDescription = null)
                }
            },
            label = { Text(stringResource(R.string.nav_tasks)) },
        )
    }
}
