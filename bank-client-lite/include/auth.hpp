#pragma once
#include <sqlite3.h>
#include <string>

// Данные аутентифицированного пользователя для проверки полномочий и выполнения операций.
struct UserInfo {
    // Идентификатор записи пользователя в таблице users.
    int id{};
    // Ссылка на роль; по ней определяется матрица разрешений.
    int role_id{};
    // Имя учётной записи, используемое при входе и в журналах.
    std::string login;
    // Символьный код роли, управляющий доступными пользовательскими сценариями.
    std::string role_code;
};

// Создаёт стойкий хеш пароля с индивидуальной случайной солью.
std::string hash_password(const std::string& password);
// Проверяет пароль по сохранённому хешу без хранения исходного пароля.
bool verify_password(const std::string& password, const std::string& encoded_hash);
// Проверяет логин, пароль и активность учётной записи; заполняет сведения о пользователе при успехе.
bool authenticate(sqlite3* db, const std::string& login, const std::string& password, UserInfo& user);
