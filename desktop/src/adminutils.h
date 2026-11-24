#pragma once

#include "models.h"

#include <QString>

// Чистые правила админ-панели: подписи, валидация, генерация временного
// пароля и предупреждения по квоте. Никаких паролей здесь не сохраняется.
namespace AdminRules {

QString roleLabel(const QString &role);
QString statusLabel(const QString &status);
QString cleanupStatusLabel(const QString &status);
QString cleanupTriggerLabel(const QString &trigger);
QString blockReasonLabel(const QString &reason);
QString auditActionLabel(const QString &action);

QString formatDateTime(qint64 ms);
QString formatUptime(int seconds);
double bytesToGib(qint64 bytes);
qint64 gibToBytes(double gib);

// Временный пароль для формы создания/сброса. 16 символов, минимум по одной
// заглавной/строчной букве, цифре и спецсимволу; используется QRandomGenerator.
QString generateTemporaryPassword();

bool isValidUsername(const QString &username);
bool isValidUuid(const QString &value);
QString validateDraft(const AdminUserDraft &draft, bool create,
                      bool generatePassword, const QString &password);

// Q/E/C в байтах. Пустая строка — настройки валидны. Проверяет Q>0,
// 0<=E<=10 ГиБ, 0<C<=Q и (если известен объём) Q+E <= 80% тома.
QString validateStorage(qint64 quotaBytes, qint64 extraBytes,
                        qint64 cleanupBytes, qint64 volumeBytes);

bool quotaVolumeWarning(qint64 quotaBytes, qint64 extraBytes,
                        qint64 volumeBytes);
int quotaVolumePercent(qint64 quotaBytes, qint64 extraBytes,
                       qint64 volumeBytes);
QString quotaVolumeWarningText(qint64 quotaBytes, qint64 extraBytes,
                               qint64 volumeBytes);

QString auditDetailsSummary(const QJsonObject &details, int maxChars = 140);

} // namespace AdminRules
