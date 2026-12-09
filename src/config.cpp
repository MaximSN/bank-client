#include "config.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <stdexcept>

namespace {
std::string trim(std::string value) {
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char c){ return std::isspace(c); });
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char c){ return std::isspace(c); }).base();
    if (first >= last) return {};
    return std::string(first, last);
}
void set_defaults(Config& config) {
    config.menu_json = R"MENU([{"label":"Клиенты и личный кабинет","children":[{"label":"Карточка клиента","operation":"client.view","handler":"client.view"},{"label":"Создать клиента","operation":"client.create","handler":"client.create"},{"label":"Редактировать карточку клиента","operation":"client.update","handler":"client.update"},{"label":"Изменить пароль","operation":"user.change_password","handler":"user.password"}]},{"label":"Счета","children":[{"label":"Показать счета","operation":"account.view","handler":"account.view"},{"label":"Открыть счёт","operation":"account.open","handler":"account.open"},{"label":"Закрыть счёт","operations":["account.close_request","account.close"],"handler":"account.close"},{"label":"Заблокировать счёт","operation":"account.block","handler":"account.block"},{"label":"Разблокировать счёт","operation":"account.unblock","handler":"account.unblock"}]},{"label":"Карты","children":[{"label":"Показать карты","operation":"card.view","handler":"card.view"},{"label":"Открыть карту","operation":"card.issue","handler":"card.issue"},{"label":"Закрыть карту","operation":"card.close","handler":"card.close"},{"label":"Заблокировать карту","operation":"card.block","handler":"card.block"},{"label":"Разблокировать карту","operation":"card.unblock","handler":"card.unblock"}]},{"label":"Денежные операции","children":[{"label":"Выполнить денежную операцию","operation":"transaction.create","handler":"transaction.create"},{"label":"История операций","operation":"transaction.view","handler":"transaction.view"},{"label":"Отменить созданную операцию","operation":"transaction.cancel","handler":"transaction.cancel"},{"label":"Сторнировать операцию","operation":"transaction.reverse","handler":"transaction.reverse"}]},{"label":"Управление пользователями","children":[{"label":"Учётные записи: создание, блокировка и роли","operation":"user.manage","handler":"admin.users"},{"label":"Доступные операции и права ролей","operation":"permissions.manage","handler":"admin.permissions"}]},{"label":"Журналы","children":[{"label":"Журнал действий","operation":"audit.view","handler":"admin.audit"},{"label":"Журнал безопасности","operation":"security_log.view","handler":"admin.security"}]}])MENU";
}
}

Config load_config(const std::string& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("Не удалось открыть конфигурационный файл: " + path);
    Config config;
    set_defaults(config);
    std::string line, section;
    while (std::getline(input, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = trim(line.substr(1, line.size() - 2));
            continue;
        }
        const auto pos = line.find('=');
        if (pos == std::string::npos) continue;
        const auto key = trim(line.substr(0, pos));
        const auto value = trim(line.substr(pos + 1));
        if (section == "application" && key == "database_path") config.database_path = value;
        else if (section == "menu" && key == "json") config.menu_json = value;
        else if (section == "admin" && key == "login") config.admin_login = value;
        else if (section == "admin" && key == "password") config.admin_password = value;
    }
    if (config.admin_login.empty() || config.admin_password.empty() || config.admin_password == "CHANGE_ME_BEFORE_FIRST_START")
        throw std::runtime_error("Задайте admin.login и admin.password в конфигурационном файле.");
    const auto& password = config.admin_password;
    if (password.size() < 8 ||
        !std::any_of(password.begin(), password.end(), [](unsigned char c){ return std::isupper(c); }) ||
        !std::any_of(password.begin(), password.end(), [](unsigned char c){ return std::islower(c); }) ||
        !std::any_of(password.begin(), password.end(), [](unsigned char c){ return std::isdigit(c); }) ||
        !std::any_of(password.begin(), password.end(), [](unsigned char c){ return !std::isalnum(c); }))
        throw std::runtime_error("Пароль первого администратора должен содержать минимум 8 символов, верхний и нижний регистр, цифру и спецсимвол.");
    return config;
}
