package com.lanchat.android.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import com.lanchat.android.AppUiState
import com.lanchat.android.R
import com.lanchat.android.data.ServerConfig

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun LoginScreen(
    state: AppUiState,
    onLogin: (server: String, fingerprint: String, username: String, password: String) -> Unit,
    onDiscoverFingerprint: (server: String) -> Unit,
    onBackToPairing: () -> Unit,
) {
    var server by rememberSaveable {
        mutableStateOf(
            state.server?.displayAddress ?: ServerConfig.DEFAULT_SERVER_INPUT,
        )
    }
    var fingerprint by rememberSaveable { mutableStateOf(state.server?.fingerprint.orEmpty()) }
    LaunchedEffect(state.discoveredFingerprint) {
        state.discoveredFingerprint?.let { fingerprint = it }
    }
    var username by rememberSaveable { mutableStateOf("") }
    // Пароль намеренно не сохраняется в saved state/bundle и никуда не пишется.
    var password by remember { mutableStateOf("") }

    Scaffold { innerPadding ->
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(innerPadding)
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 20.dp, vertical = 8.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            TextButton(
                onClick = onBackToPairing,
                enabled = !state.busy,
            ) {
                Text(stringResource(R.string.login_back))
            }

            Text(
                text = stringResource(R.string.login_title),
                style = MaterialTheme.typography.headlineSmall,
                fontWeight = FontWeight.SemiBold,
            )
            Text(
                text = stringResource(R.string.login_subtitle),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )

            state.error?.let { ErrorBanner(it) }
            state.statusMessage?.let { InfoBanner(it) }

            OutlinedTextField(
                value = server,
                onValueChange = { server = it },
                label = { Text(stringResource(R.string.login_server_label)) },
                placeholder = { Text(stringResource(R.string.login_server_hint)) },
                singleLine = true,
                enabled = !state.busy,
                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri),
                modifier = Modifier.fillMaxWidth(),
            )

            OutlinedTextField(
                value = fingerprint,
                onValueChange = { fingerprint = it },
                label = { Text(stringResource(R.string.login_fingerprint_label)) },
                placeholder = { Text(stringResource(R.string.login_fingerprint_hint)) },
                singleLine = true,
                enabled = !state.busy && !state.discoveringFingerprint,
                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Ascii),
                modifier = Modifier.fillMaxWidth(),
            )
            TextButton(
                onClick = { onDiscoverFingerprint(server) },
                enabled = !state.busy && !state.discoveringFingerprint,
            ) {
                Text(stringResource(R.string.login_discover_ca))
            }
            Text(
                text = stringResource(R.string.login_discover_note),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )

            OutlinedTextField(
                value = username,
                onValueChange = { username = it },
                label = { Text(stringResource(R.string.login_username_label)) },
                singleLine = true,
                enabled = !state.busy,
                modifier = Modifier.fillMaxWidth(),
            )

            OutlinedTextField(
                value = password,
                onValueChange = { password = it },
                label = { Text(stringResource(R.string.login_password_label)) },
                singleLine = true,
                enabled = !state.busy,
                visualTransformation = PasswordVisualTransformation(),
                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Password),
                modifier = Modifier.fillMaxWidth(),
            )

            Text(
                text = stringResource(R.string.login_password_note),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )

            if (state.busy || state.discoveringFingerprint) {
                LinearProgressIndicator(modifier = Modifier.fillMaxWidth())
            }

            Button(
                onClick = { onLogin(server, fingerprint, username, password) },
                enabled = !state.busy && !state.discoveringFingerprint,
                modifier = Modifier
                    .fillMaxWidth()
                    .height(52.dp),
            ) {
                Text(stringResource(R.string.login_button))
            }
        }
    }
}
