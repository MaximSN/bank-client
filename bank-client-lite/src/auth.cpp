#include "auth.hpp"
#include <openssl/evp.h>
#include <openssl/crypto.h>
#include <stdexcept>
#include <openssl/rand.h>
#include <array>
#include <iomanip>
#include <sstream>
#include <vector>

// Вспомогательные преобразования формата хеша; наружу они не экспортируются.
namespace {
// Кодирует бинарную соль или хеш в шестнадцатеричную строку для хранения в БД.
std::string hex_encode(const unsigned char* data, std::size_t size) {
    std::ostringstream out;
    out << std::hex << std::setfill('0');
    for (std::size_t i = 0; i < size; ++i) out << std::setw(2) << static_cast<unsigned>(data[i]);
    return out.str();
}
// Восстанавливает бинарные данные из шестнадцатеричного представления.
std::vector<unsigned char> hex_decode(const std::string& value) {
    std::vector<unsigned char> out;
    if (value.size() % 2) return out;
    for (std::size_t i = 0; i < value.size(); i += 2) out.push_back(static_cast<unsigned char>(std::stoul(value.substr(i, 2), nullptr, 16)));
    return out;
}
}

// Формирует PBKDF2-HMAC-SHA256 с уникальной случайной солью и заданным числом итераций.
std::string hash_password(const std::string& password) {
    constexpr int iterations = 310000;
    std::array<unsigned char, 16> salt{};
    std::array<unsigned char, 32> hash{};
    if (RAND_bytes(salt.data(), static_cast<int>(salt.size())) != 1) throw std::runtime_error("Не удалось создать соль пароля");
    if (PKCS5_PBKDF2_HMAC(password.c_str(), static_cast<int>(password.size()), salt.data(), static_cast<int>(salt.size()), iterations, EVP_sha256(), static_cast<int>(hash.size()), hash.data()) != 1)
        throw std::runtime_error("Не удалось вычислить хеш пароля");
    return "pbkdf2_sha256$" + std::to_string(iterations) + "$" + hex_encode(salt.data(), salt.size()) + "$" + hex_encode(hash.data(), hash.size());
}

// Разбирает сохранённый формат, повторно вычисляет PBKDF2 и сравнивает хеши в постоянное время.
bool verify_password(const std::string& password, const std::string& encoded_hash) {
    std::istringstream input(encoded_hash);
    std::string algorithm, iterations_text, salt_text, hash_text;
    if (!std::getline(input, algorithm, '$') || !std::getline(input, iterations_text, '$') || !std::getline(input, salt_text, '$') || !std::getline(input, hash_text)) return false;
    if (algorithm != "pbkdf2_sha256") return false;
    const int iterations = std::stoi(iterations_text);
    const auto salt = hex_decode(salt_text);
    const auto expected = hex_decode(hash_text);
    if (salt.empty() || expected.empty()) return false;
    std::vector<unsigned char> actual(expected.size());
    if (PKCS5_PBKDF2_HMAC(password.c_str(), static_cast<int>(password.size()), salt.data(), static_cast<int>(salt.size()), iterations, EVP_sha256(), static_cast<int>(actual.size()), actual.data()) != 1) return false;
    return CRYPTO_memcmp(actual.data(), expected.data(), expected.size()) == 0;
}

// Допускает вход только активной учётной записи с корректным паролем; роль загружается из БД.
bool authenticate(sqlite3* db, const std::string& login, const std::string& password, UserInfo& user) {
    const char* sql = "SELECT u.id,u.role_id,u.login,u.password_hash,r.code FROM users u JOIN roles r ON r.id=u.role_id WHERE u.login=? AND u.status='active'";
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(statement, 1, login.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = false;
    if (sqlite3_step(statement) == SQLITE_ROW) {
        const auto* hash = reinterpret_cast<const char*>(sqlite3_column_text(statement, 3));
        if (hash && verify_password(password, hash)) {
            user.id = sqlite3_column_int(statement, 0);
            user.role_id = sqlite3_column_int(statement, 1);
            user.login = reinterpret_cast<const char*>(sqlite3_column_text(statement, 2));
            user.role_code = reinterpret_cast<const char*>(sqlite3_column_text(statement, 4));
            ok = true;
        }
    }
    sqlite3_finalize(statement);
    return ok;
}
