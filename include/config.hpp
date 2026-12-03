#pragma once
#include <map>
#include <string>
#include <vector>

struct AccountPolicy {
    bool allow_negative_balance{false};
    long long max_operation_rub{0};
    long long daily_withdrawal_rub{0};
    long long daily_transfer_rub{0};
    std::vector<std::string> allowed_operations;
};

struct Config {
    std::string database_path{"./data/bank-client.sqlite3"};
    std::string admin_login;
    std::string admin_password;
    std::map<std::string, AccountPolicy> account_policies;
    std::string menu_json;
};

Config load_config(const std::string& path);
