#pragma once
#include "config.hpp"
#include <sqlite3.h>
#include <string>

class Database {
public:
    explicit Database(const Config& config);
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    sqlite3* handle() const { return db_; }
    void initialize(const Config& config);
private:
    sqlite3* db_{nullptr};
};
