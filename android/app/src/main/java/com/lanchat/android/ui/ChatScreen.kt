package com.lanchat.android.ui

import android.app.Activity
import android.content.ClipData
import android.content.Intent
import android.net.Uri
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.automirrored.filled.Send
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Person
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Share
import androidx.compose.material.icons.filled.Star
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.lanchat.android.AppUiState
import com.lanchat.android.AttachmentUploadStatus
import com.lanchat.android.PendingAttachmentUi
import com.lanchat.android.R
import com.lanchat.android.data.AttachmentDto
import com.lanchat.android.data.ProtocolJson
import com.lanchat.android.data.SavedRetention
import com.lanchat.android.data.TaskPermissions
import com.lanchat.android.data.attachmentsFromJson
import com.lanchat.android.data.db.ChatEntity
import com.lanchat.android.data.db.MessageEntity
import com.lanchat.android.data.db.TaskEntity
import com.lanchat.android.data.formatFileSize
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ChatScreen(
    state: AppUiState,
    onBack: () -> Unit,
    onSend: (String) -> Unit,
    onRetryOutbox: () -> Unit,
    onAttachFiles: (List<Uri>) -> Unit,
    onCancelAttachment: (String) -> Unit,
    onRetryAttachment: (String) -> Unit,
    onRemoveAttachment: (String) -> Unit,
    onDownloadAttachment: (AttachmentDto, Uri) -> Unit,
    onShareAttachment: (AttachmentDto) -> Unit,
    onConsumeShareRequest: () -> Unit,
    onSaveAttachment: (AttachmentDto) -> Unit,
    onCreateTaskFromMessage: (MessageEntity) -> Unit,
    onCreateTaskForUser: (String, String) -> Unit,
    onOpenTask: (String) -> Unit,
) {
    val chat = state.selectedChat
    val context = LocalContext.current
    var draft by rememberSaveable(chat?.id) { mutableStateOf("") }
    var saveCandidate by remember { mutableStateOf<AttachmentDto?>(null) }
    var downloadCandidate by remember { mutableStateOf<AttachmentDto?>(null) }
    var taskCandidate by remember { mutableStateOf<MessageEntity?>(null) }
    var participantsVisible by remember { mutableStateOf(false) }
    val listState = rememberLazyListState()
    val canCreateTask = TaskPermissions.canCreate(state.session?.role.orEmpty())
    val tasksById = remember(state.tasks) { state.tasks.associateBy { it.id } }
    val myUserId = state.session?.userId.orEmpty()

    val attachLauncher = rememberLauncherForActivityResult(
        ActivityResultContracts.OpenMultipleDocuments(),
    ) { uris ->
        if (uris.isNotEmpty()) onAttachFiles(uris)
    }
    val downloadLauncher = rememberLauncherForActivityResult(
        ActivityResultContracts.StartActivityForResult(),
    ) { result ->
        val target = downloadCandidate
        downloadCandidate = null
        if (result.resultCode == Activity.RESULT_OK && target != null) {
            result.data?.data?.let { uri ->
                onDownloadAttachment(target, uri)
            }
        }
    }

    BackHandler(onBack = onBack)

    LaunchedEffect(state.messages.size, chat?.id) {
        if (state.messages.isNotEmpty()) {
            listState.animateScrollToItem(state.messages.lastIndex)
        }
    }

    LaunchedEffect(state.shareRequest) {
        val request = state.shareRequest ?: return@LaunchedEffect
        val send = Intent(Intent.ACTION_SEND).apply {
            type = request.mime
            putExtra(Intent.EXTRA_STREAM, request.uri)
            putExtra(Intent.EXTRA_TITLE, request.filename)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            clipData = ClipData.newUri(
                context.contentResolver,
                request.filename,
                request.uri,
            )
        }
        runCatching {
            context.startActivity(
                Intent.createChooser(send, context.getString(R.string.share_chooser)),
            )
        }
        onConsumeShareRequest()
    }

    val pending = state.pendingAttachments
    val uploading = pending.any { it.isUploading }
    val uploadBlocked = pending.any {
        it.status == AttachmentUploadStatus.FAILED ||
            it.status == AttachmentUploadStatus.CANCELLED ||
            it.isUploading
    }
    val hasUploaded = pending.any { it.isUploaded }
    val canSend = draft.isNotBlank() || (hasUploaded && !uploadBlocked)

    Scaffold(
        modifier = Modifier.imePadding(),
        topBar = {
            TopAppBar(
                navigationIcon = {
                    IconButton(onClick = onBack) {
                        Icon(
                            imageVector = Icons.AutoMirrored.Filled.ArrowBack,
                            contentDescription = stringResource(R.string.chat_back),
                        )
                    }
                },
                title = {
                    Column {
                        Text(
                            text = chat?.displayTitle() ?: stringResource(R.string.chat_title_fallback),
                            fontWeight = FontWeight.SemiBold,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                        )
                        if (chat?.isSaved == true) {
                            Text(
                                text = stringResource(R.string.saved_chat_notice),
                                style = MaterialTheme.typography.bodySmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        }
                    }
                },
                actions = {
                    IconButton(onClick = { participantsVisible = true }) {
                        Icon(
                            imageVector = Icons.Default.Person,
                            contentDescription = stringResource(R.string.task_participants_title),
                        )
                    }
                    if (state.chats.firstOrNull { it.chat.id == chat?.id }?.isPinned == true) {
                        Icon(
                            imageVector = Icons.Default.Star,
                            contentDescription = stringResource(R.string.chat_pinned_marker),
                            modifier = Modifier.padding(end = 16.dp),
                            tint = MaterialTheme.colorScheme.primary,
                        )
                    }
                },
            )
        },
        bottomBar = {
            Column {
                state.statusMessage?.let { message ->
                    Text(
                        text = message,
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(horizontal = 16.dp, vertical = 4.dp),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.primary,
                    )
                }
                state.sendError?.let { error ->
                    Text(
                        text = error,
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(horizontal = 16.dp, vertical = 4.dp),
                        color = MaterialTheme.colorScheme.error,
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
                state.attachmentError?.let { error ->
                    Text(
                        text = error,
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(horizontal = 16.dp, vertical = 4.dp),
                        color = MaterialTheme.colorScheme.error,
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
                state.taskActionError?.let { error ->
                    Text(
                        text = error,
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(horizontal = 16.dp, vertical = 4.dp),
                        color = MaterialTheme.colorScheme.error,
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
                if (state.messages.any { it.isFailed }) {
                    TextButton(
                        onClick = onRetryOutbox,
                        modifier = Modifier.padding(horizontal = 8.dp),
                    ) {
                        Text(stringResource(R.string.chat_retry_outbox))
                    }
                }
                if (pending.isNotEmpty()) {
                    LazyColumn(
                        modifier = Modifier
                            .fillMaxWidth()
                            .heightIn(max = 220.dp)
                            .padding(horizontal = 12.dp),
                        verticalArrangement = Arrangement.spacedBy(4.dp),
                    ) {
                        items(pending, key = { it.localId }) { item ->
                            PendingAttachmentRow(
                                item = item,
                                onCancel = { onCancelAttachment(item.localId) },
                                onRetry = { onRetryAttachment(item.localId) },
                                onRemove = { onRemoveAttachment(item.localId) },
                            )
                        }
                    }
                }
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 12.dp, vertical = 8.dp),
                    verticalAlignment = Alignment.Bottom,
                ) {
                    IconButton(
                        onClick = { attachLauncher.launch(arrayOf("*/*")) },
                        enabled = pending.size < 10,
                    ) {
                        Icon(
                            painter = painterResource(R.drawable.ic_attach_file),
                            contentDescription = stringResource(R.string.chat_attach_file),
                            tint = MaterialTheme.colorScheme.primary,
                        )
                    }
                    OutlinedTextField(
                        value = draft,
                        onValueChange = {
                            if (it.length <= 10_000) draft = it
                        },
                        modifier = Modifier.weight(1f),
                        placeholder = { Text(stringResource(R.string.chat_composer_hint)) },
                        maxLines = 5,
                    )
                    Spacer(Modifier.width(8.dp))
                    IconButton(
                        onClick = {
                            val value = draft.trim()
                            if (value.isNotEmpty() || hasUploaded) {
                                onSend(value)
                                if (!uploadBlocked) draft = ""
                            }
                        },
                        enabled = canSend,
                    ) {
                        Icon(
                            imageVector = Icons.AutoMirrored.Filled.Send,
                            contentDescription = stringResource(R.string.chat_send),
                            tint = if (canSend) {
                                MaterialTheme.colorScheme.primary
                            } else {
                                MaterialTheme.colorScheme.onSurfaceVariant
                            },
                        )
                    }
                }
            }
        },
    ) { innerPadding ->
        Box(
            modifier = Modifier
                .fillMaxSize()
                .padding(innerPadding),
        ) {
            if (state.messages.isEmpty()) {
                Column(
                    modifier = Modifier
                        .fillMaxSize()
                        .padding(24.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Center,
                ) {
                    Text(
                        text = stringResource(R.string.chat_empty),
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
            } else {
                LazyColumn(
                    state = listState,
                    modifier = Modifier
                        .fillMaxSize()
                        .padding(horizontal = 12.dp),
                    verticalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    item {
                        Spacer(Modifier.size(8.dp))
                    }
                    items(state.messages, key = { it.id }) { message ->
                        val task = message.taskId?.let { tasksById[it] }
                        MessageBubble(
                            message = message,
                            isOwn = message.senderId == state.session?.userId,
                            chat = chat,
                            task = task,
                            canCreateTask = canCreateTask,
                            onLongPress = { taskCandidate = message },
                            onOpenTask = onOpenTask,
                            onDownload = { attachment ->
                                downloadCandidate = attachment
                                val intent = Intent(Intent.ACTION_CREATE_DOCUMENT)
                                    .addCategory(Intent.CATEGORY_OPENABLE)
                                    .setType(
                                        attachment.mime.ifBlank {
                                            "application/octet-stream"
                                        },
                                    )
                                    .putExtra(Intent.EXTRA_TITLE, attachment.displayName)
                                runCatching { downloadLauncher.launch(intent) }
                            },
                            onShare = onShareAttachment,
                            onSave = { saveCandidate = it },
                        )
                    }
                    item {
                        Spacer(Modifier.size(8.dp))
                    }
                }
            }

            if (state.syncing && state.messages.isEmpty()) {
                CircularProgressIndicator(
                    modifier = Modifier
                        .align(Alignment.TopCenter)
                        .padding(16.dp)
                        .size(22.dp),
                    strokeWidth = 2.dp,
                )
            }
            if (uploading && pending.isNotEmpty()) {
                CircularProgressIndicator(
                    modifier = Modifier
                        .align(Alignment.TopEnd)
                        .padding(16.dp)
                        .size(20.dp),
                    strokeWidth = 2.dp,
                )
            }
        }
    }

    saveCandidate?.let { attachment ->
        AlertDialog(
            onDismissRequest = { saveCandidate = null },
            title = { Text(stringResource(R.string.saved_save_title)) },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text(SavedRetention.NOTICE)
                    Text(
                        text = stringResource(
                            R.string.saved_save_file_details,
                            attachment.displayName,
                            formatFileSize(attachment.size),
                        ),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
            },
            confirmButton = {
                TextButton(
                    onClick = {
                        onSaveAttachment(attachment)
                        saveCandidate = null
                    },
                ) {
                    Text(stringResource(R.string.saved_save_confirm))
                }
            },
            dismissButton = {
                TextButton(onClick = { saveCandidate = null }) {
                    Text(stringResource(R.string.cancel))
                }
            },
        )
    }

    taskCandidate?.let { message ->
        AlertDialog(
            onDismissRequest = { taskCandidate = null },
            title = { Text(stringResource(R.string.task_submit_create)) },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text(
                        text = message.text?.takeIf { it.isNotBlank() }
                            ?: stringResource(R.string.chat_attachment),
                        style = MaterialTheme.typography.bodySmall,
                        maxLines = 3,
                        overflow = TextOverflow.Ellipsis,
                    )
                    Text(
                        text = stringResource(R.string.task_assignee_readonly),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
            },
            confirmButton = {
                TextButton(
                    onClick = {
                        taskCandidate = null
                        onCreateTaskFromMessage(message)
                    },
                ) {
                    Text(stringResource(R.string.task_submit_create))
                }
            },
            dismissButton = {
                TextButton(onClick = { taskCandidate = null }) {
                    Text(stringResource(R.string.cancel))
                }
            },
        )
    }

    if (participantsVisible) {
        ParticipantsDialog(
            chat = chat,
            myUserId = myUserId,
            canCreateTask = canCreateTask,
            onDismiss = { participantsVisible = false },
            onCreateTaskForUser = { userId, name ->
                participantsVisible = false
                onCreateTaskForUser(userId, name)
            },
        )
    }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun ParticipantsDialog(
    chat: ChatEntity?,
    myUserId: String,
    canCreateTask: Boolean,
    onDismiss: () -> Unit,
    onCreateTaskForUser: (String, String) -> Unit,
) {
    val members = remember(chat?.membersJson) {
        ProtocolJson.membersFromJson(chat?.membersJson)
    }
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.task_participants_title)) },
        text = {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .heightIn(max = 420.dp),
                verticalArrangement = Arrangement.spacedBy(4.dp),
            ) {
                if (canCreateTask) {
                    Text(
                        text = stringResource(R.string.task_participants_hint),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
                LazyColumn(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    items(members, key = { it.userId }) { member ->
                        Column(
                            modifier = Modifier
                                .fillMaxWidth()
                                .combinedClickable(
                                    onClick = {},
                                    onLongClick = {
                                        if (canCreateTask && member.userId != myUserId) {
                                            onCreateTaskForUser(
                                                member.userId,
                                                member.displayName,
                                            )
                                        }
                                    },
                                )
                                .padding(vertical = 10.dp),
                        ) {
                            Text(
                                text = if (member.userId == myUserId) {
                                    "${member.displayName} (вы)"
                                } else {
                                    member.displayName
                                },
                                style = MaterialTheme.typography.bodyLarge,
                                fontWeight = FontWeight.Medium,
                            )
                            if (member.username.isNotBlank()) {
                                Text(
                                    text = "@${member.username}",
                                    style = MaterialTheme.typography.bodySmall,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                )
                            }
                            HorizontalDivider(modifier = Modifier.padding(top = 8.dp))
                        }
                    }
                }
            }
        },
        confirmButton = {
            TextButton(onClick = onDismiss) {
                Text(stringResource(R.string.task_action_close))
            }
        },
    )
}

@Composable
private fun PendingAttachmentRow(
    item: PendingAttachmentUi,
    onCancel: () -> Unit,
    onRetry: () -> Unit,
    onRemove: () -> Unit,
) {
    Surface(
        tonalElevation = 1.dp,
        shape = RoundedCornerShape(10.dp),
        modifier = Modifier.fillMaxWidth(),
    ) {
        Column(modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(
                    text = attachmentGlyph(item.mime, null),
                    style = MaterialTheme.typography.titleMedium,
                )
                Spacer(Modifier.width(8.dp))
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = item.filename,
                        style = MaterialTheme.typography.bodySmall,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                    Text(
                        text = when (item.status) {
                            AttachmentUploadStatus.PREPARING ->
                                stringResource(R.string.attachment_preparing)
                            AttachmentUploadStatus.UPLOADING -> stringResource(
                                R.string.attachment_upload_progress,
                                formatFileSize(item.uploadedBytes),
                                formatFileSize(item.size),
                            )
                            AttachmentUploadStatus.UPLOADED ->
                                stringResource(R.string.attachment_ready, formatFileSize(item.size))
                            AttachmentUploadStatus.FAILED ->
                                item.error ?: stringResource(R.string.attachment_failed)
                            AttachmentUploadStatus.CANCELLED ->
                                stringResource(R.string.attachment_cancelled)
                            else -> stringResource(R.string.attachment_failed)
                        },
                        style = MaterialTheme.typography.labelSmall,
                        color = if (item.status == AttachmentUploadStatus.FAILED) {
                            MaterialTheme.colorScheme.error
                        } else {
                            MaterialTheme.colorScheme.onSurfaceVariant
                        },
                        maxLines = 2,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
                if (item.isUploading) {
                    IconButton(onClick = onCancel, modifier = Modifier.size(36.dp)) {
                        Icon(
                            Icons.Default.Close,
                            contentDescription = stringResource(R.string.attachment_cancel),
                        )
                    }
                } else if (item.canRetry) {
                    IconButton(onClick = onRetry, modifier = Modifier.size(36.dp)) {
                        Icon(
                            Icons.Default.Refresh,
                            contentDescription = stringResource(R.string.attachment_retry),
                        )
                    }
                }
                IconButton(onClick = onRemove, modifier = Modifier.size(36.dp)) {
                    Icon(
                        Icons.Default.Close,
                        contentDescription = stringResource(R.string.attachment_remove),
                    )
                }
            }
            if (item.isUploading) {
                LinearProgressIndicator(
                    progress = { item.progress.coerceIn(0f, 1f) },
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(top = 4.dp),
                )
            }
        }
    }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun MessageBubble(
    message: MessageEntity,
    isOwn: Boolean,
    chat: ChatEntity?,
    task: TaskEntity?,
    canCreateTask: Boolean,
    onLongPress: () -> Unit,
    onOpenTask: (String) -> Unit,
    onDownload: (AttachmentDto) -> Unit,
    onShare: (AttachmentDto) -> Unit,
    onSave: (AttachmentDto) -> Unit,
) {
    val bubbleColor = if (isOwn) {
        MaterialTheme.colorScheme.primaryContainer
    } else {
        MaterialTheme.colorScheme.surfaceVariant
    }
    val textColor = if (isOwn) {
        MaterialTheme.colorScheme.onPrimaryContainer
    } else {
        MaterialTheme.colorScheme.onSurfaceVariant
    }
    val alignment = if (isOwn) Alignment.CenterEnd else Alignment.CenterStart
    val isTaskCard = message.type == "task" || message.taskId != null
    val status = when {
        message.isFailed -> message.errorMessage ?: stringResource(R.string.chat_status_failed)
        message.isPending -> stringResource(R.string.chat_status_sending)
        message.deletedAt != null -> stringResource(R.string.chat_deleted)
        else -> null
    }
    val attachments = if (message.deletedAt == null) {
        attachmentsFromJson(message.attachmentsJson)
    } else {
        emptyList()
    }

    Box(
        modifier = Modifier.fillMaxWidth(),
        contentAlignment = alignment,
    ) {
        Surface(
            shape = RoundedCornerShape(
                topStart = 16.dp,
                topEnd = 16.dp,
                bottomStart = if (isOwn) 16.dp else 4.dp,
                bottomEnd = if (isOwn) 4.dp else 16.dp,
            ),
            color = bubbleColor,
            modifier = Modifier
                .widthIn(max = 360.dp)
                .combinedClickable(
                    onClick = {
                        if (isTaskCard) message.taskId?.let(onOpenTask)
                    },
                    onLongClick = {
                        if (canCreateTask && !isTaskCard) onLongPress()
                    },
                ),
        ) {
            Column(
                modifier = Modifier.padding(horizontal = 12.dp, vertical = 8.dp),
                verticalArrangement = Arrangement.spacedBy(4.dp),
            ) {
                if (!isOwn) {
                    Text(
                        text = message.senderName
                            ?: chat?.memberName(message.senderId)
                            ?: stringResource(R.string.chat_unknown_sender),
                        style = MaterialTheme.typography.labelSmall,
                        fontWeight = FontWeight.SemiBold,
                        color = textColor,
                    )
                }
                if (isTaskCard) {
                    if (task != null) {
                        TaskCard(
                            task = task,
                            assigneeName = taskAssigneeName(task, chat),
                            compact = true,
                            onClick = { onOpenTask(task.id) },
                        )
                    } else {
                        Surface(
                            tonalElevation = 1.dp,
                            shape = RoundedCornerShape(10.dp),
                            modifier = Modifier.fillMaxWidth(),
                        ) {
                            Text(
                                text = stringResource(R.string.task_card_loading),
                                style = MaterialTheme.typography.bodyMedium,
                                color = textColor,
                                modifier = Modifier.padding(10.dp),
                            )
                        }
                    }
                } else {
                    if (attachments.isNotEmpty()) {
                        attachments.forEach { attachment ->
                            AttachmentRow(
                                attachment = attachment,
                                textColor = textColor,
                                onDownload = onDownload,
                                onShare = onShare,
                                onSave = onSave,
                            )
                        }
                    }
                    val body = when {
                        message.deletedAt != null -> stringResource(R.string.chat_deleted)
                        !message.text.isNullOrBlank() -> message.text.orEmpty()
                        attachments.isNotEmpty() -> ""
                        else -> stringResource(R.string.chat_attachment)
                    }
                    if (body.isNotEmpty()) {
                        Text(
                            text = body,
                            style = MaterialTheme.typography.bodyLarge,
                            color = textColor,
                            fontStyle = if (message.deletedAt != null) {
                                FontStyle.Italic
                            } else {
                                FontStyle.Normal
                            },
                        )
                    }
                }
                Row(
                    modifier = Modifier.align(Alignment.End),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    status?.let {
                        Text(
                            text = it,
                            style = MaterialTheme.typography.labelSmall,
                            color = if (message.isFailed) {
                                MaterialTheme.colorScheme.error
                            } else {
                                textColor
                            },
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                        )
                        Spacer(Modifier.width(6.dp))
                    }
                    Text(
                        text = formatMessageTime(message.createdAt),
                        style = MaterialTheme.typography.labelSmall,
                        color = textColor,
                    )
                }
            }
        }
    }
}

@Composable
private fun taskAssigneeName(task: TaskEntity, chat: ChatEntity?): String =
    chat?.memberName(task.assigneeId) ?: stringResource(R.string.task_employee_fallback)

/**
 * Строка вложения: имя, размер, тип и действия. HTML/SVG и превью не
 * рендерятся inline — только метаданные и явное скачивание/share.
 */
@Composable
private fun AttachmentRow(
    attachment: AttachmentDto,
    textColor: androidx.compose.ui.graphics.Color,
    onDownload: (AttachmentDto) -> Unit,
    onShare: (AttachmentDto) -> Unit,
    onSave: (AttachmentDto) -> Unit,
) {
    Surface(
        color = MaterialTheme.colorScheme.surface.copy(alpha = 0.35f),
        shape = RoundedCornerShape(10.dp),
        modifier = Modifier.fillMaxWidth(),
    ) {
        Column(modifier = Modifier.padding(horizontal = 8.dp, vertical = 6.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(
                    text = attachmentGlyph(attachment.mime, attachment.kind),
                    style = MaterialTheme.typography.titleMedium,
                )
                Spacer(Modifier.width(8.dp))
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = attachment.displayName,
                        style = MaterialTheme.typography.bodyMedium,
                        fontWeight = FontWeight.Medium,
                        color = textColor,
                        maxLines = 2,
                        overflow = TextOverflow.Ellipsis,
                    )
                    Text(
                        text = if (attachment.isDeleted) {
                            stringResource(R.string.attachment_deleted)
                        } else {
                            "${formatFileSize(attachment.size)} · ${attachmentKindLabel(attachment)}"
                        },
                        style = MaterialTheme.typography.labelSmall,
                        color = if (attachment.isDeleted) {
                            MaterialTheme.colorScheme.error
                        } else {
                            textColor
                        },
                    )
                }
            }
            if (!attachment.isDeleted) {
                Row(
                    modifier = Modifier.align(Alignment.End),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    IconButton(
                        onClick = { onDownload(attachment) },
                        modifier = Modifier.size(34.dp),
                    ) {
                        Icon(
                            painter = painterResource(R.drawable.ic_download),
                            contentDescription = stringResource(R.string.attachment_download),
                            tint = textColor,
                            modifier = Modifier.size(18.dp),
                        )
                    }
                    IconButton(
                        onClick = { onShare(attachment) },
                        modifier = Modifier.size(34.dp),
                    ) {
                        Icon(
                            imageVector = Icons.Default.Share,
                            contentDescription = stringResource(R.string.attachment_share),
                            tint = textColor,
                            modifier = Modifier.size(18.dp),
                        )
                    }
                    IconButton(
                        onClick = { onSave(attachment) },
                        modifier = Modifier.size(34.dp),
                    ) {
                        Icon(
                            imageVector = Icons.Default.Star,
                            contentDescription = stringResource(R.string.saved_save_title),
                            tint = textColor,
                            modifier = Modifier.size(18.dp),
                        )
                    }
                }
            }
        }
    }
}

private fun attachmentGlyph(mime: String, kind: String?): String = when {
    kind == "image" || mime.startsWith("image/") -> "🖼"
    kind == "video" || mime.startsWith("video/") -> "🎬"
    kind == "audio" || mime.startsWith("audio/") -> "🎵"
    kind == "archive" || mime.contains("zip") -> "🗜"
    else -> "📄"
}

private fun attachmentKindLabel(attachment: AttachmentDto): String = when {
    attachment.kind == "image" || attachment.mime.startsWith("image/") -> "изображение"
    attachment.kind == "video" || attachment.mime.startsWith("video/") -> "видео"
    attachment.kind == "audio" || attachment.mime.startsWith("audio/") -> "аудио"
    attachment.kind == "archive" || attachment.mime.contains("zip") -> "архив"
    attachment.kind == "document" -> "документ"
    else -> "файл"
}

private fun formatMessageTime(epochMillis: Long): String {
    if (epochMillis <= 0) return ""
    return DateTimeFormatter.ofPattern("HH:mm").format(
        Instant.ofEpochMilli(epochMillis).atZone(ZoneId.systemDefault()),
    )
}

private fun ChatEntity.memberName(userId: String?): String? {
    if (userId == null) return null
    return com.lanchat.android.data.ProtocolJson.membersFromJson(membersJson)
        .firstOrNull { it.userId == userId }
        ?.displayName
        ?.takeIf { it.isNotBlank() }
}
