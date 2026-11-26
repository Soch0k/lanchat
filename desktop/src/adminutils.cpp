#include "adminutils.h"

#include <QDateTime>
#include <QHash>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTimeZone>
#include <QUuid>

namespace AdminRules {

namespace {

constexpr qint64 kGiB = 1024LL * 1024LL * 1024LL;
constexpr qint64 kMaxExtraBytes = 10LL * kGiB;

QString translated(const QString &value, const QString &fallback)
{
    return value.trimmed().isEmpty() ? fallback : value;
}

} // namespace

QString roleLabel(const QString &role)
{
    if (role == QStringLiteral("admin")) {
        return QStringLiteral("Администратор");
    }
    if (role == QStringLiteral("manager")) {
        return QStringLiteral("Руководитель");
    }
    if (role == QStringLiteral("employee")) {
        return QStringLiteral("Сотрудник");
    }
    return translated(role, QStringLiteral("Не указана"));
}

QString statusLabel(const QString &status)
{
    if (status == QStringLiteral("active")) {
        return QStringLiteral("Активен");
    }
    if (status == QStringLiteral("disabled")) {
        return QStringLiteral("Отключён");
    }
    return translated(status, QStringLiteral("Не указан"));
}

QString cleanupStatusLabel(const QString &status)
{
    if (status == QStringLiteral("running")) {
        return QStringLiteral("Выполняется");
    }
    if (status == QStringLiteral("completed")) {
        return QStringLiteral("Завершена");
    }
    if (status == QStringLiteral("failed")) {
        return QStringLiteral("Ошибка");
    }
    if (status == QStringLiteral("partial")) {
        return QStringLiteral("Завершена частично");
    }
    return translated(status, QStringLiteral("Неизвестно"));
}

QString cleanupTriggerLabel(const QString &trigger)
{
    if (trigger == QStringLiteral("scheduled")) {
        return QStringLiteral("по расписанию");
    }
    if (trigger == QStringLiteral("manual")) {
        return QStringLiteral("вручную");
    }
    if (trigger == QStringLiteral("upload_pressure")) {
        return QStringLiteral("при загрузке");
    }
    if (trigger == QStringLiteral("disk_pressure")) {
        return QStringLiteral("при нехватке диска");
    }
    return translated(trigger, QStringLiteral("—"));
}

QString blockReasonLabel(const QString &reason)
{
    if (reason == QStringLiteral("quota_exceeded")) {
        return QStringLiteral("превышена квота");
    }
    if (reason == QStringLiteral("disk_full")) {
        return QStringLiteral("недостаточно места на диске");
    }
    if (reason == QStringLiteral("protected_over_quota")) {
        return QStringLiteral("защищённые файлы больше квоты");
    }
    if (reason == QStringLiteral("cleanup_in_progress")) {
        return QStringLiteral("идёт очистка");
    }
    return translated(reason, QString());
}

QString auditActionLabel(const QString &action)
{
    // Сервер пишет admin.user_created, контракт в примерах использует
    // user.create. Поддерживаем оба варианта, неизвестное показываем как есть.
    static const QHash<QString, QString> labels{
        {QStringLiteral("user.create"), QStringLiteral("Создан пользователь")},
        {QStringLiteral("admin.user_created"),
         QStringLiteral("Создан пользователь")},
        {QStringLiteral("user.update"), QStringLiteral("Изменён пользователь")},
        {QStringLiteral("admin.user_updated"),
         QStringLiteral("Изменён пользователь")},
        {QStringLiteral("user.disable"),
         QStringLiteral("Пользователь отключён")},
        {QStringLiteral("admin.user_disabled"),
         QStringLiteral("Пользователь отключён")},
        {QStringLiteral("user.enable"),
         QStringLiteral("Пользователь включён")},
        {QStringLiteral("admin.user_enabled"),
         QStringLiteral("Пользователь включён")},
        {QStringLiteral("admin.user_deleted"),
         QStringLiteral("Пользователь удалён")},
        {QStringLiteral("user.reset_password"),
         QStringLiteral("Сброшен пароль")},
        {QStringLiteral("admin.password_reset"),
         QStringLiteral("Сброшен пароль")},
        {QStringLiteral("user.revoke_sessions"),
         QStringLiteral("Отозваны сессии")},
        {QStringLiteral("admin.sessions_revoked"),
         QStringLiteral("Отозваны сессии")},
        {QStringLiteral("admin.session_revoked"),
         QStringLiteral("Отозвана сессия")},
        {QStringLiteral("storage.update"),
         QStringLiteral("Изменены настройки хранилища")},
        {QStringLiteral("admin.storage_updated"),
         QStringLiteral("Изменены настройки хранилища")},
        {QStringLiteral("storage.cleanup"),
         QStringLiteral("Запущена очистка")},
        {QStringLiteral("admin.storage_cleanup"),
         QStringLiteral("Запущена очистка")},
        {QStringLiteral("rdp.launch"),
         QStringLiteral("Запущен RDP")},
        {QStringLiteral("support.rdp_launched"),
         QStringLiteral("Запущен RDP")},
        {QStringLiteral("protected.remove"),
         QStringLiteral("Удалено защищённое вложение")},
        {QStringLiteral("auth.login"), QStringLiteral("Вход")},
        {QStringLiteral("auth.login_failed"),
         QStringLiteral("Неудачный вход")},
        {QStringLiteral("auth.logout"), QStringLiteral("Выход")},
        {QStringLiteral("auth.password_changed"),
         QStringLiteral("Смена пароля")},
        {QStringLiteral("auth.session_revoked"),
         QStringLiteral("Сессия отозвана")},
        {QStringLiteral("bootstrap.completed"),
         QStringLiteral("Создан первый администратор")},
    };
    const auto it = labels.constFind(action);
    if (it == labels.constEnd()) {
        return translated(action, QStringLiteral("—"));
    }
    return it.value();
}

QString formatDateTime(qint64 ms)
{
    if (ms <= 0) {
        return QStringLiteral("—");
    }
    return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC)
        .toLocalTime()
        .toString(QStringLiteral("dd.MM.yyyy HH:mm:ss"));
}

QString formatUptime(int seconds)
{
    if (seconds <= 0) {
        return QStringLiteral("—");
    }
    const int days = seconds / 86400;
    const int hours = (seconds % 86400) / 3600;
    const int minutes = (seconds % 3600) / 60;
    QStringList parts;
    if (days > 0) {
        parts.append(QStringLiteral("%1 д").arg(days));
    }
    if (hours > 0 || days > 0) {
        parts.append(QStringLiteral("%1 ч").arg(hours));
    }
    parts.append(QStringLiteral("%1 мин").arg(minutes));
    return parts.join(QLatin1Char(' '));
}

double bytesToGib(qint64 bytes)
{
    return static_cast<double>(bytes) / static_cast<double>(kGiB);
}

qint64 gibToBytes(double gib)
{
    if (gib <= 0.0) {
        return 0;
    }
    return static_cast<qint64>(gib * static_cast<double>(kGiB) + 0.5);
}

QString generateTemporaryPassword()
{
    // Без похожих символов (0/O, 1/l/I), чтобы пароль было легко продиктовать.
    static const QString upper = QStringLiteral("ABCDEFGHJKLMNPQRSTUVWXYZ");
    static const QString lower = QStringLiteral("abcdefghijkmnopqrstuvwxyz");
    static const QString digits = QStringLiteral("23456789");
    static const QString symbols = QStringLiteral("!@#$%^&*-_=+");
    const QString all = upper + lower + digits + symbols;

    auto pick = [](const QString &alphabet) {
        return alphabet.at(QRandomGenerator::system()->bounded(
            alphabet.size()));
    };

    QString password;
    password.append(pick(upper));
    password.append(pick(lower));
    password.append(pick(digits));
    password.append(pick(symbols));
    while (password.size() < 16) {
        password.append(pick(all));
    }

    // Перемешиваем, чтобы обязательные символы не стояли в начале.
    for (int index = password.size() - 1; index > 0; --index) {
        const int other =
            QRandomGenerator::system()->bounded(index + 1);
        const QChar saved = password.at(index);
        password[index] = password.at(other);
        password[other] = saved;
    }
    return password;
}

bool isValidUsername(const QString &username)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[a-z0-9._-]{3,64}$"));
    return pattern.match(username.trimmed()).hasMatch();
}

bool isValidUuid(const QString &value)
{
    if (value.trimmed().isEmpty()) {
        return false;
    }
    return !QUuid(value.trimmed()).isNull();
}

QString validateDraft(const AdminUserDraft &draft, bool create,
                      bool generatePassword, const QString &password)
{
    if (draft.fullName.trimmed().isEmpty()) {
        return QStringLiteral("Укажите ФИО сотрудника.");
    }
    if (draft.fullName.trimmed().size() > 200) {
        return QStringLiteral("ФИО не должно превышать 200 символов.");
    }
    if (create) {
        if (draft.username.trimmed().isEmpty()) {
            return QStringLiteral("Укажите логин.");
        }
        if (!isValidUsername(draft.username)) {
            return QStringLiteral(
                "Логин должен состоять из 3–64 строчных латинских букв, "
                "цифр, точки, дефиса или подчёркивания.");
        }
    }
    if (draft.role != QStringLiteral("admin")
        && draft.role != QStringLiteral("manager")
        && draft.role != QStringLiteral("employee")) {
        return QStringLiteral("Выберите роль сотрудника.");
    }
    if (draft.position.trimmed().size() > 200) {
        return QStringLiteral("Должность не должна превышать 200 символов.");
    }
    if (draft.workplace.trimmed().size() > 200) {
        return QStringLiteral("Место работы не должно превышать 200 символов.");
    }
    if (draft.department.trimmed().size() > 200) {
        return QStringLiteral("Подразделение не должно превышать 200 символов.");
    }
    if (!draft.managerId.trimmed().isEmpty()
        && !isValidUuid(draft.managerId)) {
        return QStringLiteral("ID руководителя должен быть UUID.");
    }
    const QString email = draft.email.trimmed();
    if (!email.isEmpty()
        && (!email.contains(QLatin1Char('@'))
            || email.indexOf(QLatin1Char('@')) == 0
            || !email.contains(QLatin1Char('.')))) {
        return QStringLiteral("Проверьте адрес электронной почты.");
    }
    if (create && !generatePassword) {
        if (password.size() < 10) {
            return QStringLiteral(
                "Временный пароль должен содержать не менее 10 символов.");
        }
        if (password.size() > 256) {
            return QStringLiteral(
                "Временный пароль не должен превышать 256 символов.");
        }
    }
    return QString();
}

QString validateStorage(qint64 quotaBytes, qint64 extraBytes,
                        qint64 cleanupBytes, qint64 volumeBytes)
{
    if (quotaBytes <= 0) {
        return QStringLiteral("Базовая квота Q должна быть больше нуля.");
    }
    if (extraBytes < 0) {
        return QStringLiteral("Дневная надбавка E не может быть отрицательной.");
    }
    if (extraBytes > kMaxExtraBytes) {
        return QStringLiteral("Дневная надбавка E не должна превышать 10 ГиБ.");
    }
    if (cleanupBytes <= 0) {
        return QStringLiteral("Очищаемый объём C должен быть больше нуля.");
    }
    if (cleanupBytes > quotaBytes) {
        return QStringLiteral("Очищаемый объём C не может превышать Q.");
    }
    if (volumeBytes > 0) {
        const qint64 limit =
            static_cast<qint64>(static_cast<double>(volumeBytes) * 0.8);
        if (quotaBytes + extraBytes > limit) {
            return QStringLiteral(
                "Q + E превышает 80% объёма диска. Уменьшите квоту или "
                "надбавку.");
        }
    }
    return QString();
}

bool quotaVolumeWarning(qint64 quotaBytes, qint64 extraBytes,
                        qint64 volumeBytes)
{
    if (volumeBytes <= 0 || quotaBytes < 0 || extraBytes < 0) {
        return false;
    }
    return static_cast<double>(quotaBytes + extraBytes)
        > static_cast<double>(volumeBytes) * 0.8;
}

int quotaVolumePercent(qint64 quotaBytes, qint64 extraBytes,
                       qint64 volumeBytes)
{
    if (volumeBytes <= 0 || quotaBytes + extraBytes <= 0) {
        return 0;
    }
    return qRound(100.0 * static_cast<double>(quotaBytes + extraBytes)
                  / static_cast<double>(volumeBytes));
}

QString quotaVolumeWarningText(qint64 quotaBytes, qint64 extraBytes,
                               qint64 volumeBytes)
{
    if (volumeBytes <= 0) {
        return QStringLiteral(
            "Объём диска неизвестен: проверьте, что Q + E оставляет запас "
            "для reserve и backup.");
    }
    const int percent = quotaVolumePercent(quotaBytes, extraBytes,
                                           volumeBytes);
    if (quotaVolumeWarning(quotaBytes, extraBytes, volumeBytes)) {
        return QStringLiteral(
            "Внимание: Q + E занимают %1% тома (больше 80%). Уменьшите "
            "квоту или надбавку.")
            .arg(percent);
    }
    return QStringLiteral(
        "Q + E занимают %1% тома. Рекомендуемый предел — 80%.")
        .arg(percent);
}

QString auditDetailsSummary(const QJsonObject &details, int maxChars)
{
    if (details.isEmpty()) {
        return QString();
    }
    const QString compact = QString::fromUtf8(
        QJsonDocument(details).toJson(QJsonDocument::Compact));
    if (maxChars > 0 && compact.size() > maxChars) {
        return compact.left(maxChars) + QStringLiteral("…");
    }
    return compact;
}

} // namespace AdminRules
