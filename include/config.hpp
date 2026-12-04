#pragma once
#include <map>
#include <string>
#include <vector>

// Бизнес-политика банковского типа счёта: овердрафт, лимиты и разрешённые виды операций.
struct AccountPolicy {
    // Бизнес-флаг, разрешающий уходить в отрицательный баланс.
    bool allow_negative_balance{false};
    // Максимальный размер одной операции в рублях.
    long long max_operation_rub{0};
    // Предельная сумма списаний за календарный день.
    long long daily_withdrawal_rub{0};
    // Предельная сумма переводов и платежей за календарный день.
    long long daily_transfer_rub{0};
    // Список кодов денежных операций, разрешённых для типа счёта.
    std::vector<std::string> allowed_operations;
};

// Сводные параметры запуска приложения, подключения к БД и настройки банковских продуктов.
struct Config {
    // Файл базы данных, с которым работает приложение.
    std::string database_path{"./data/bank-client.sqlite3"};
    // Логин, используемый только для первоначального создания администратора.
    std::string admin_login;
    // Начальный пароль администратора; в базе сохраняется его криптографический хеш.
    std::string admin_password;
    // Набор бизнес-политик по каждому типу банковского счёта.
    std::map<std::string, AccountPolicy> account_policies;
    // JSON-конфигурация общего меню, независимая от роли; права применяются отдельно.
    std::string menu_json;
};

// Загружает INI, применяет значения по умолчанию и проверяет обязательные параметры и лимиты.
Config load_config(const std::string& path);
