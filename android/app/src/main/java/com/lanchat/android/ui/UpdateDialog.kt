package com.lanchat.android.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.lanchat.android.AppUiState
import com.lanchat.android.R

/**
 * Неблокирующий диалог обновления: его можно закрыть и продолжить работу в
 * чатах. Скачивание идёт через pinned TLS, установка — через FileProvider и
 * системный установщик Android (без тихого самообновления).
 */
@Composable
fun UpdateDialog(
    state: AppUiState,
    onDownload: () -> Unit,
    onInstall: () -> Unit,
    onDismiss: () -> Unit,
    onOpenSettings: () -> Unit,
) {
    val update = state.updateInfo ?: return
    AlertDialog(
        onDismissRequest = onDismiss,
        title = {
            Text(
                text = stringResource(R.string.update_title),
                fontWeight = FontWeight.SemiBold,
            )
        },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(
                    text = stringResource(R.string.update_version, update.latestVersion),
                    style = MaterialTheme.typography.titleMedium,
                )
                if (update.mandatory) {
                    Text(
                        text = stringResource(R.string.update_mandatory),
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.error,
                    )
                }
                if (update.notes.isNotBlank()) {
                    Text(
                        text = stringResource(R.string.update_notes_label),
                        style = MaterialTheme.typography.bodyMedium,
                        fontWeight = FontWeight.SemiBold,
                    )
                    Text(
                        text = update.notes,
                        style = MaterialTheme.typography.bodySmall,
                        modifier = Modifier
                            .heightIn(max = 180.dp)
                            .verticalScroll(rememberScrollState()),
                    )
                }
                if (state.updateDownloading) {
                    Text(
                        text = if (state.updateProgress >= 0) {
                            stringResource(
                                R.string.update_downloading,
                                state.updateProgress,
                            )
                        } else {
                            stringResource(R.string.update_downloading_unknown)
                        },
                        style = MaterialTheme.typography.bodySmall,
                    )
                    if (state.updateProgress >= 0) {
                        LinearProgressIndicator(
                            progress = { state.updateProgress / 100f },
                            modifier = Modifier.fillMaxWidth(),
                        )
                    } else {
                        LinearProgressIndicator(modifier = Modifier.fillMaxWidth())
                    }
                }
                if (state.updateReady) {
                    Text(
                        text = stringResource(R.string.update_ready),
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
                state.updateError?.let { ErrorBanner(it) }
                if (state.updateInstallPermissionRequired) {
                    TextButton(onClick = onOpenSettings) {
                        Text(stringResource(R.string.update_open_settings))
                    }
                }
                Text(
                    text = stringResource(R.string.update_install_note),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        },
        confirmButton = {
            if (state.updateReady) {
                Button(onClick = onInstall) {
                    Text(stringResource(R.string.update_install))
                }
            } else {
                Button(
                    onClick = onDownload,
                    enabled = !state.updateDownloading,
                ) {
                    Text(stringResource(R.string.update_download))
                }
            }
        },
        dismissButton = {
            TextButton(onClick = onDismiss) {
                Text(stringResource(R.string.update_later))
            }
        },
    )
}
