#pragma once
#include <sqlite3.h>
#include <string>

struct UserInfo {
    int id{};
    int role_id{};
    std::string login;
    std::string role_code;
};

std::string hash_password(const std::string& password);
bool verify_password(const std::string& password, const std::string& encoded_hash);
bool authenticate(sqlite3* db, const std::string& login, const std::string& password, UserInfo& user);
