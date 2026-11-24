#pragma once

#include <QString>

// Сохраняемая между запусками часть сессии. Access-токен здесь никогда не
// хранится: только refresh-токен, привязанный к серверу и пользователю.
struct SecureSession
{
    QString serverUrl;
    QString userId;
    QString username;
    QString refreshToken;

    bool isValid() const
    {
        return !serverUrl.isEmpty() && !userId.isEmpty()
            && !username.isEmpty() && !refreshToken.isEmpty();
    }
};

// Хранилище refresh-токена.
//
// Windows: DPAPI (CryptProtectData/CryptUnprotectData), файл
// %LOCALAPPDATA%\LanChat\LanChatModern\session.dat.
// Linux: ~/.local/share/LanChat/session.json с правами 0600; каталог — 0700.
// Пароль и access-токен не сохраняются ни на одной платформе.
class SecureStore
{
public:
    SecureStore();

    static QString filePath();

    bool load(SecureSession *session, QString *errorMessage = nullptr) const;
    bool save(const SecureSession &session, QString *errorMessage = nullptr);
    void clear();
    bool exists() const;

private:
    static QByteArray protect(const QByteArray &plain, QString *errorMessage);
    static QByteArray unprotect(const QByteArray &stored, QString *errorMessage);
};
