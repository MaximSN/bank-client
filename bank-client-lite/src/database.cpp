#include "database.hpp"
#include "database_version.hpp"
#include <sqlite3.h>
#include <stdexcept>
#include <string>

// Вспомогательные операции с метаданными схемы SQLite.
namespace {
// Возвращает максимальную зарегистрированную версию схемы или 0 для неинициализированной БД.
int read_schema_version(sqlite3* db) {
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT COALESCE(MAX(version),0) FROM schema_version", -1, &statement, nullptr) != SQLITE_OK)
        throw std::runtime_error("Не удалось прочитать версию базы данных. Используйте подготовленную базу данных версии 5.");
    const int version = sqlite3_step(statement) == SQLITE_ROW ? sqlite3_column_int(statement, 0) : 0;
    sqlite3_finalize(statement);
    return version;
}
}

// Открывает рабочее соединение, включает параметры SQLite и проверяет версию схемы.
Database::Database(const Config& config) {
    if (sqlite3_open_v2(config.database_path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        const std::string message = db_ ? sqlite3_errmsg(db_) : "Не удалось открыть базу данных SQLite";
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        throw std::runtime_error(message);
    }

    try {
        sqlite3_busy_timeout(db_, 5000);
        char* error = nullptr;
        if (sqlite3_exec(db_, "PRAGMA foreign_keys=ON;", nullptr, nullptr, &error) != SQLITE_OK) {
            const std::string message = error ? error : "Ошибка настройки SQLite";
            sqlite3_free(error);
            throw std::runtime_error(message);
        }

        const int version = read_schema_version(db_);
        if (version != EXPECTED_DATABASE_VERSION) {
            throw std::runtime_error(
                "Версия базы данных не соответствует версии приложения. Текущая версия: " +
                std::to_string(version) + ", ожидаемая: " +
                std::to_string(EXPECTED_DATABASE_VERSION) +
                ". Используйте подготовленную базу данных версии 5."
            );
        }
    } catch (...) {
        sqlite3_close(db_);
        db_ = nullptr;
        throw;
    }
}

// Закрывает соединение при завершении жизненного цикла объекта.
Database::~Database() {
    if (db_) sqlite3_close(db_);
}
