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
bool parse_bool(const std::string& value) {
    if (value == "true" || value == "1" || value == "yes") return true;
    if (value == "false" || value == "0" || value == "no") return false;
    throw std::runtime_error("Недопустимое логическое значение в конфигурации: " + value);
}
std::vector<std::string> split(const std::string& value) {
    std::vector<std::string> result;
    std::size_t start = 0;
    while (start <= value.size()) {
        const auto end = value.find(',', start);
        auto item = trim(value.substr(start, end == std::string::npos ? std::string::npos : end - start));
        if (!item.empty()) result.push_back(item);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return result;
}
void set_defaults(Config& c) {
    c.menu_json = R"MENU({"client":[{"label":"Личный кабинет","children":[{"label":"Моя карточка и счета","operation":"client.view_own","handler":"client.profile"},{"label":"Изменить пароль","operation":"user.change_password","handler":"client.password"}]},{"label":"Операции и счета","children":[{"label":"Выполнить денежную операцию","operation":"transaction.view_own","handler":"client.transaction.create"},{"label":"История операций","operation":"transaction.view_own","handler":"client.transaction.history"},{"label":"Запросить закрытие счёта","operation":"account.close_request","handler":"client.account.close_request"},{"label":"Отменить созданную операцию","operation":"transaction.cancel","handler":"client.transaction.cancel"}]},{"label":"Карты","children":[{"label":"Управление картой","operation":"card.block_own","handler":"client.card.manage"}]}],"employee":[{"label":"Клиенты","children":[{"label":"Создать клиента","operation":"client.create","handler":"employee.client.create"},{"label":"Найти и открыть карточку","operation":"client.view_any","handler":"employee.client.view"},{"label":"Редактировать карточку","operation":"client.update","handler":"employee.client.update"}]},{"label":"Счета и карты","children":[{"label":"Открыть счёт","operation":"account.open","handler":"employee.account.open"},{"label":"Выпустить карту","operation":"card.issue","handler":"employee.card.issue"},{"label":"Изменить статус счёта","operation":"account.block","handler":"employee.account.status"},{"label":"Изменить статус карты","operation":"card.block_any","handler":"employee.card.status"}]},{"label":"Операции","children":[{"label":"Выполнить операцию для клиента","operation":"client.view_any","handler":"employee.transaction.create"},{"label":"История операций клиента","operation":"transaction.view_all","handler":"employee.transaction.history"},{"label":"Сторнировать операцию","operation":"transaction.reverse","handler":"employee.transaction.reverse"},{"label":"Отменить созданную операцию","operation":"transaction.cancel","handler":"employee.transaction.cancel"}]},{"label":"Обслуживание","children":[{"label":"Сбросить пароль клиента","operation":"user.password_reset","handler":"employee.user.password_reset"},{"label":"Обработать запросы закрытия счетов","operation":"account.close","handler":"employee.account.close_requests"},{"label":"Блокировка учётной записи клиента","operation":"user.block","handler":"employee.user.client_status"}]}],"admin":[{"label":"Управление пользователями","children":[{"label":"Учётные записи","operation":"user.change_role","handler":"admin.users"},{"label":"Доступные операции и права ролей","operation":"permissions.manage","handler":"admin.permissions"}]},{"label":"Журналы","children":[{"label":"Журнал действий","operation":"audit.view","handler":"admin.audit"},{"label":"Журнал безопасности","operation":"security_log.view","handler":"admin.security"}]},{"label":"Счета и карты","children":[{"label":"Управление картами","operation":"card.block_any","handler":"admin.cards"},{"label":"Статус счёта","operation":"account.block","handler":"admin.accounts"},{"label":"Банковские продукты","operation":"audit.view","handler":"admin.products"}]}]})MENU";
    c.account_policies["current"] = {false, 500000, 1000000, 500000, {"deposit","withdraw","transfer_own","transfer_internal","external_card","external_details"}};
    c.account_policies["savings"] = {false, 300000, 500000, 300000, {"deposit","withdraw","transfer_own","transfer_internal","external_details"}};
    c.account_policies["deposit"] = {false, 1000000, 0, 0, {"deposit"}};
    c.account_policies["credit"] = {true, 300000, 500000, 200000, {"deposit","withdraw","transfer_own","transfer_internal","external_card","external_details"}};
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
        if (line.front() == '[' && line.back() == ']') { section = trim(line.substr(1, line.size() - 2)); continue; }
        const auto pos = line.find('=');
        if (pos == std::string::npos) continue;
        const auto key = trim(line.substr(0, pos));
        const auto value = trim(line.substr(pos + 1));
        if (section == "application" && key == "database_path") config.database_path = value;
        else if (section == "menu" && key == "json") config.menu_json = value;
        else if (section == "admin" && key == "login") config.admin_login = value;
        else if (section == "admin" && key == "password") config.admin_password = value;
        else if (section.rfind("account.", 0) == 0) {
            const auto code = section.substr(8);
            auto it = config.account_policies.find(code);
            if (it == config.account_policies.end()) throw std::runtime_error("Неизвестный тип счёта в конфигурации: " + code);
            if (key == "allow_negative_balance") it->second.allow_negative_balance = parse_bool(value);
            else if (key == "max_operation_rub") it->second.max_operation_rub = std::stoll(value);
            else if (key == "daily_withdrawal_rub") it->second.daily_withdrawal_rub = std::stoll(value);
            else if (key == "daily_transfer_rub") it->second.daily_transfer_rub = std::stoll(value);
            else if (key == "allowed_operations") it->second.allowed_operations = split(value);
        }
    }
    if (config.admin_login.empty() || config.admin_password.empty() || config.admin_password == "CHANGE_ME_BEFORE_FIRST_START")
        throw std::runtime_error("Задайте admin.login и admin.password в конфигурационном файле.");
    const auto& admin_password = config.admin_password;
    if (admin_password.size() < 8 || !std::any_of(admin_password.begin(), admin_password.end(), [](unsigned char c){ return std::isupper(c); }) || !std::any_of(admin_password.begin(), admin_password.end(), [](unsigned char c){ return std::islower(c); }) || !std::any_of(admin_password.begin(), admin_password.end(), [](unsigned char c){ return std::isdigit(c); }) || !std::any_of(admin_password.begin(), admin_password.end(), [](unsigned char c){ return !std::isalnum(c); }))
        throw std::runtime_error("Пароль первого администратора должен содержать минимум 8 символов, верхний и нижний регистр, цифру и спецсимвол.");
    for (const auto& [code, p] : config.account_policies) {
        if (p.max_operation_rub < 0 || p.daily_withdrawal_rub < 0 || p.daily_transfer_rub < 0)
            throw std::runtime_error("Лимиты типа счёта не могут быть отрицательными: " + code);
    }
    return config;
}
