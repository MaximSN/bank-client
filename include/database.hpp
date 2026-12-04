#pragma once
#include "config.hpp"
#include <sqlite3.h>

// RAII-обёртка над соединением SQLite: открывает БД при создании и закрывает при уничтожении.
class Database {
public:
    explicit Database(const Config& config);
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    sqlite3* handle() const { return db_; }
private:
    sqlite3* db_{nullptr};
};
