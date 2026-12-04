#pragma once
#include "config.hpp"
#include <sqlite3.h>

// RAII-обёртка над соединением SQLite: открывает БД при создании и закрывает при уничтожении.
class Database {
public:
    // Открывает соединение и проверяет актуальность версии схемы перед работой приложения.
    explicit Database(const Config& config);
    // Закрывает соединение SQLite и освобождает связанные ресурсы.
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    // Предоставляет внутренний дескриптор SQLite вызывающим компонентам.
    sqlite3* handle() const { return db_; }
private:
    sqlite3* db_{nullptr};
};
