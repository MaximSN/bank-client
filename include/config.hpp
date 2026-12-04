#pragma once
#include <map>
#include <string>
#include <vector>

// Бизнес-политика банковского типа счёта: овердрафт, лимиты и разрешённые виды операций.
struct AccountPolicy {
    bool allow_negative_balance{false};
    long long max_operation_rub{0};
    long long daily_withdrawal_rub{0};
    long long daily_transfer_rub{0};
    std::vector<std::string> allowed_operations;
};

// Сводные параметры запуска приложения, подключения к БД и настройки банковских продуктов.
struct Config {
    std::string database_path{"./data/bank-client.sqlite3"};
    std::string admin_login;
    std::string admin_password;
    std::map<std::string, AccountPolicy> account_policies;
    std::string menu_json;
};

// Загружает INI, применяет значения по умолчанию и проверяет обязательные параметры и лимиты.
Config load_config(const std::string& path);
