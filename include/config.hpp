#pragma once
#include <string>

struct Config {
    std::string database_path{"./data/bank-client.sqlite3"};
    std::string admin_login;
    std::string admin_password;
    std::string menu_json;
};

Config load_config(const std::string& path);
