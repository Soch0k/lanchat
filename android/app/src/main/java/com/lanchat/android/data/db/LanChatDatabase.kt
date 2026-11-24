package com.lanchat.android.data.db

import android.content.Context
import androidx.room.Database
import androidx.room.Room
import androidx.room.RoomDatabase
import androidx.room.migration.Migration

/**
 * Локальный кэш LanChat Android.
 *
 * Версия 1 — первая схема. Схема экспортируется KSP в `app/schemas/…/1.json`;
 * при изменении таблиц нужно поднять version, добавить Migration и проверить
 * её `MigrationTestHelper`-тестом. Деструктивный fallback намеренно не включён:
 * потеря непрочитанных сообщений и outbox недопустима.
 */
@Database(
    entities = [
        ChatEntity::class,
        MessageEntity::class,
        SyncStateEntity::class,
        PinEntity::class,
    ],
    version = LanChatDatabase.VERSION,
    exportSchema = true,
)
abstract class LanChatDatabase : RoomDatabase() {

    abstract fun dao(): LanChatDao

    companion object {
        const val VERSION = 1
        const val NAME = "lanchat.db"

        /** Сюда добавляются миграции при изменении схемы. */
        val MIGRATIONS: Array<Migration> = emptyArray()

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
