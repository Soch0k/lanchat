package com.lanchat.android.data.db

import android.content.Context
import androidx.room.Database
import androidx.room.Room
import androidx.room.RoomDatabase
import androidx.room.migration.Migration
import androidx.sqlite.db.SupportSQLiteDatabase

/**
 * Локальный кэш LanChat Android.
 *
 * Версия 3 добавляет задания: tasks, task_events, task_id карточки в messages
 * и last_message_task_id в chats. Схема экспортируется KSP в
 * `app/schemas/…/3.json`; при следующем изменении таблиц нужно поднять version
 * и добавить Migration. Деструктивный fallback намеренно не включён.
 */
@Database(
    entities = [
        ChatEntity::class,
        MessageEntity::class,
        SyncStateEntity::class,
        PinEntity::class,
        SavedItemEntity::class,
        TaskEntity::class,
        TaskEventEntity::class,
    ],
    version = LanChatDatabase.VERSION,
    exportSchema = true,
)
abstract class LanChatDatabase : RoomDatabase() {

    abstract fun dao(): LanChatDao

    companion object {
        const val VERSION = 3
        const val NAME = "lanchat.db"

        /**
         * 1 → 2: вложения и «Избранное». Байты файлов в Room не попадают —
         * только JSON-метаданные (id, имя, MIME, размер, SHA-256).
         */
        val MIGRATION_1_2 = object : Migration(1, 2) {
            override fun migrate(db: SupportSQLiteDatabase) {
                db.execSQL("ALTER TABLE messages ADD COLUMN attachments_json TEXT")
                db.execSQL("ALTER TABLE messages ADD COLUMN attachment_ids_json TEXT")
                db.execSQL(
                    """
                    CREATE TABLE IF NOT EXISTS saved_items (
                        id TEXT NOT NULL PRIMARY KEY,
                        user_id TEXT NOT NULL,
                        message_id TEXT,
                        attachment_id TEXT,
                        created_at INTEGER NOT NULL,
                        protected INTEGER NOT NULL,
                        retention_notice TEXT NOT NULL,
                        filename TEXT,
                        mime TEXT,
                        size INTEGER,
                        kind TEXT,
                        message_text TEXT
                    )
                    """.trimIndent(),
                )
                db.execSQL(
                    "CREATE INDEX IF NOT EXISTS index_saved_items_created_at " +
                        "ON saved_items(created_at)",
                )
                db.execSQL(
                    "CREATE INDEX IF NOT EXISTS index_saved_items_attachment_id " +
                        "ON saved_items(attachment_id)",
                )
                db.execSQL(
                    "CREATE INDEX IF NOT EXISTS index_saved_items_message_id " +
                        "ON saved_items(message_id)",
                )
            }
        }

        /**
         * 2 → 3: задания. Карточка задания — обычное сообщение с task_id,
         * полный текст/аудит задания лежит в tasks/task_events.
         */
        val MIGRATION_2_3 = object : Migration(2, 3) {
            override fun migrate(db: SupportSQLiteDatabase) {
                db.execSQL("ALTER TABLE messages ADD COLUMN task_id TEXT")
                db.execSQL("ALTER TABLE chats ADD COLUMN last_message_task_id TEXT")
                db.execSQL(
                    """
                    CREATE TABLE IF NOT EXISTS tasks (
                        id TEXT NOT NULL PRIMARY KEY,
                        chat_id TEXT NOT NULL,
                        source_message_id TEXT,
                        creator_id TEXT NOT NULL,
                        assignee_id TEXT NOT NULL,
                        title TEXT NOT NULL,
                        description TEXT,
                        priority TEXT NOT NULL,
                        due_date TEXT,
                        status TEXT NOT NULL,
                        created_at INTEGER NOT NULL,
                        updated_at INTEGER NOT NULL,
                        completed_at INTEGER,
                        cancelled_at INTEGER,
                        overdue INTEGER NOT NULL,
                        task_card_message_id TEXT,
                        attachments_json TEXT,
                        last_event_seq INTEGER NOT NULL
                    )
                    """.trimIndent(),
                )
                db.execSQL("CREATE INDEX IF NOT EXISTS index_tasks_chat_id ON tasks(chat_id)")
                db.execSQL(
                    "CREATE INDEX IF NOT EXISTS index_tasks_assignee_id ON tasks(assignee_id)",
                )
                db.execSQL(
                    "CREATE INDEX IF NOT EXISTS index_tasks_creator_id ON tasks(creator_id)",
                )
                db.execSQL("CREATE INDEX IF NOT EXISTS index_tasks_status ON tasks(status)")
                db.execSQL("CREATE INDEX IF NOT EXISTS index_tasks_due_date ON tasks(due_date)")
                db.execSQL(
                    "CREATE INDEX IF NOT EXISTS index_tasks_updated_at ON tasks(updated_at)",
                )
                db.execSQL(
                    """
                    CREATE TABLE IF NOT EXISTS task_events (
                        id TEXT NOT NULL PRIMARY KEY,
                        task_id TEXT NOT NULL,
                        actor_id TEXT,
                        type TEXT NOT NULL,
                        from_status TEXT,
                        to_status TEXT,
                        payload TEXT NOT NULL,
                        created_at INTEGER NOT NULL
                    )
                    """.trimIndent(),
                )
                db.execSQL(
                    "CREATE INDEX IF NOT EXISTS index_task_events_task_id " +
                        "ON task_events(task_id)",
                )
                db.execSQL(
                    "CREATE INDEX IF NOT EXISTS index_task_events_created_at " +
                        "ON task_events(created_at)",
                )
            }
        }

        /** Сюда добавляются миграции при изменении схемы. */
        val MIGRATIONS: Array<Migration> = arrayOf(MIGRATION_1_2, MIGRATION_2_3)

        @Volatile
        private var instance: LanChatDatabase? = null

        fun get(context: Context): LanChatDatabase {
            return instance ?: synchronized(this) {
                instance ?: build(context.applicationContext).also { instance = it }
            }
        }

        fun build(context: Context): LanChatDatabase =
            Room.databaseBuilder(context, LanChatDatabase::class.java, NAME)
                .addMigrations(*MIGRATIONS)
                .build()
    }
}
