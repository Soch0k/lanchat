package com.lanchat.android.ui

import android.Manifest
import android.content.pm.PackageManager
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ElevatedCard
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.core.content.ContextCompat
import com.journeyapps.barcodescanner.ScanContract
import com.journeyapps.barcodescanner.ScanOptions
import com.lanchat.android.AppUiState
import com.lanchat.android.R

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun PairingScreen(
    state: AppUiState,
    onQrScanned: (String) -> Unit,
    onRetryRedeem: () -> Unit,
    onOpenLogin: () -> Unit,
    onCameraDenied: () -> Unit,
) {
    val context = LocalContext.current
    val scanPrompt = stringResource(R.string.scan_prompt)
    val scanOptions = remember(scanPrompt) {
        ScanOptions().apply {
            setDesiredBarcodeFormats(ScanOptions.QR_CODE)
            setPrompt(scanPrompt)
            setBeepEnabled(false)
            setOrientationLocked(false)
            setBarcodeImageEnabled(false)
        }
    }

    val scanContract = remember { ScanContract() }
    val cameraPermissionContract = remember { ActivityResultContracts.RequestPermission() }
    val scanLauncher = rememberLauncherForActivityResult(scanContract) { result ->
        result.contents
            ?.takeIf { it.isNotBlank() }
            ?.let(onQrScanned)
    }
    val cameraPermissionLauncher = rememberLauncherForActivityResult(
        cameraPermissionContract,
    ) { granted ->
        if (granted) {
            scanLauncher.launch(scanOptions)
        } else {
            onCameraDenied()
        }
    }

    val launchScanner: () -> Unit = {
        val granted = ContextCompat.checkSelfPermission(
            context,
            Manifest.permission.CAMERA,
        ) == PackageManager.PERMISSION_GRANTED
        if (granted) {
            scanLauncher.launch(scanOptions)
        } else {
            cameraPermissionLauncher.launch(Manifest.permission.CAMERA)
        }
    }

    Scaffold { innerPadding ->
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(innerPadding)
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 20.dp, vertical = 16.dp),
            verticalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            Text(
                text = stringResource(R.string.pairing_title),
                style = MaterialTheme.typography.headlineSmall,
                fontWeight = FontWeight.SemiBold,
            )
            Text(
                text = stringResource(R.string.pairing_subtitle),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )

            InstructionsCard()

            if (state.busy) {
                LinearProgressIndicator(modifier = Modifier.fillMaxWidth())
            }

            state.error?.let { ErrorBanner(it) }
            state.statusMessage?.let { InfoBanner(it) }

            if (state.server == null || state.pendingPairingToken == null) {
                Button(
                    onClick = launchScanner,
                    enabled = !state.busy,
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(52.dp),
                ) {
                    Text(stringResource(R.string.pairing_scan))
                }
            } else {
                SavedPairingCard(
                    state = state,
                    onRetryRedeem = onRetryRedeem,
                    onScanAgain = launchScanner,
                )
            }

            Text(
                text = stringResource(R.string.pairing_token_ttl),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )

            TextButton(
                onClick = onOpenLogin,
                enabled = !state.busy,
                modifier = Modifier.fillMaxWidth(),
            ) {
                Text(stringResource(R.string.pairing_login_fallback))
            }
        }
    }
}

@Composable
private fun InstructionsCard() {
    ElevatedCard(modifier = Modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            Text(
                text = stringResource(R.string.pairing_steps_title),
                style = MaterialTheme.typography.titleMedium,
                fontWeight = FontWeight.SemiBold,
            )
            InstructionStep(1, stringResource(R.string.pairing_step_1))
            InstructionStep(2, stringResource(R.string.pairing_step_2))
            InstructionStep(3, stringResource(R.string.pairing_step_3))
        }
    }
}

@Composable
private fun InstructionStep(number: Int, text: String) {
    Row {
        Text(
            text = "$number.",
            modifier = Modifier.width(24.dp),
            style = MaterialTheme.typography.bodyMedium,
            fontWeight = FontWeight.Medium,
        )
        Text(
            text = text,
            style = MaterialTheme.typography.bodyMedium,
        )
    }
}

@Composable
private fun SavedPairingCard(
    state: AppUiState,
    onRetryRedeem: () -> Unit,
    onScanAgain: () -> Unit,
) {
    val server = state.server ?: return

    ElevatedCard(modifier = Modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            Text(
                text = stringResource(R.string.pairing_saved_title),
                style = MaterialTheme.typography.titleMedium,
                fontWeight = FontWeight.SemiBold,
            )
            Text(
                text = stringResource(R.string.server_label, server.host, server.port),
                style = MaterialTheme.typography.bodyMedium,
            )
            Text(
                text = stringResource(R.string.fingerprint_label, server.fingerprint),
                style = MaterialTheme.typography.bodySmall,
                fontFamily = FontFamily.Monospace,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )

            NetworkStatusRow(available = state.onLan)

            Text(
                text = stringResource(R.string.pairing_waiting_wifi),
                style = MaterialTheme.typography.titleSmall,
                fontWeight = FontWeight.SemiBold,
            )
            Text(
                text = stringResource(R.string.pairing_wifi_hint),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )

            Spacer(Modifier.height(2.dp))

            Button(
                onClick = onRetryRedeem,
                enabled = !state.busy,
                modifier = Modifier
                    .fillMaxWidth()
                    .height(52.dp),
            ) {
                Text(stringResource(R.string.pairing_retry_redeem))
            }
            OutlinedButton(
                onClick = onScanAgain,
                enabled = !state.busy,
                modifier = Modifier.fillMaxWidth(),
            ) {
                Text(stringResource(R.string.pairing_scan_again))
            }
        }
    }
}
