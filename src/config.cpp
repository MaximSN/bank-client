#include "config.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <stdexcept>

// Внутренние функции разбора INI и приведения значений к типам.
namespace {
// Удаляет пробельные символы по краям строки конфигурации.
std::string trim(std::string value) {
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char c){ return std::isspace(c); });
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char c){ return std::isspace(c); }).base();
    if (first >= last) return {};
    return std::string(first, last);
}
// Преобразует поддерживаемые текстовые значения в bool и отклоняет неизвестные варианты.
bool parse_bool(const std::string& value) {
    if (value == "true" || value == "1" || value == "yes") return true;
    if (value == "false" || value == "0" || value == "no") return false;
    throw std::runtime_error("Недопустимое логическое значение в конфигурации: " + value);
}
// Разбирает список кодов операций, разделённых запятыми.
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
// Устанавливает стандартное меню и базовые бизнес-лимиты банковских типов счетов.
void set_defaults(Config& c) {
    c.menu_json = R"MENU([{"label":"Клиенты и личный кабинет","children":[{"label":"Карточка клиента","operation":"client.view","handler":"client.view"},{"label":"Создать клиента","operation":"client.create","handler":"client.create"},{"label":"Редактировать карточку клиента","operation":"client.update","handler":"client.update"},{"label":"Изменить пароль","operation":"user.change_password","handler":"user.password"}]},{"label":"Счета","children":[{"label":"Показать счета","operation":"account.view","handler":"account.view"},{"label":"Открыть счёт","operation":"account.open","handler":"account.open"},{"label":"Закрыть счёт","operations":["account.close_request","account.close"],"handler":"account.close"},{"label":"Заблокировать счёт","operation":"account.block","handler":"account.block"},{"label":"Разблокировать счёт","operation":"account.unblock","handler":"account.unblock"}]},{"label":"Карты","children":[{"label":"Показать карты","operation":"card.view","handler":"card.view"},{"label":"Открыть карту","operation":"card.issue","handler":"card.issue"},{"label":"Закрыть карту","operation":"card.close","handler":"card.close"},{"label":"Заблокировать карту","operation":"card.block","handler":"card.block"},{"label":"Разблокировать карту","operation":"card.unblock","handler":"card.unblock"}]},{"label":"Денежные операции","children":[{"label":"Выполнить денежную операцию","operation":"transaction.create","handler":"transaction.create"},{"label":"История операций","operation":"transaction.view","handler":"transaction.view"},{"label":"Отменить созданную операцию","operation":"transaction.cancel","handler":"transaction.cancel"},{"label":"Сторнировать операцию","operation":"transaction.reverse","handler":"transaction.reverse"}]},{"label":"Управление пользователями","children":[{"label":"Учётные записи: создание, блокировка и роли","operation":"user.manage","handler":"admin.users"},{"label":"Доступные операции и права ролей","operation":"permissions.manage","handler":"admin.permissions"}]},{"label":"Журналы","children":[{"label":"Журнал действий","operation":"audit.view","handler":"admin.audit"},{"label":"Журнал безопасности","operation":"security_log.view","handler":"admin.security"}]}])MENU";
    c.account_policies["current"] = {false, 500000, 1000000, 500000, {"deposit","withdraw","transfer_own","transfer_internal","external_card","external_details"}};
    c.account_policies["savings"] = {false, 300000, 500000, 300000, {"deposit","withdraw","transfer_own","transfer_internal","external_details"}};
    c.account_policies["deposit"] = {false, 1000000, 0, 0, {"deposit"}};
    c.account_policies["credit"] = {true, 300000, 500000, 200000, {"deposit","withdraw","transfer_own","transfer_internal","external_card","external_details"}};
}
}

// Загружает INI построчно; значения из файла заменяют соответствующие значения по умолчанию.
Config load_config(const std::string& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("Не удалось открыть конфигурационный файл: " + path);
    Config config;
    set_defaults(config);
    std::string line, section;
    // Конфигурация разбирается построчно, чтобы каждая пара ключ-значение относилась к текущей секции.
    while (std::getline(input, line)) {
        line = trim(line);
        // Пустые строки и строки-комментарии INI не участвуют в разборе.
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        // Заголовок секции меняет контекст интерпретации следующих параметров.
        if (line.front() == '[' && line.back() == ']') { section = trim(line.substr(1, line.size() - 2)); continue; }
        const auto pos = line.find('=');
        if (pos == std::string::npos) continue;
        const auto key = trim(line.substr(0, pos));
        const auto value = trim(line.substr(pos + 1));
        // Параметры приложения и администратора загружаются отдельно от бизнес-политик счетов.
        if (section == "application" && key == "database_path") config.database_path = value;
        else if (section == "menu" && key == "json") config.menu_json = value;
        else if (section == "admin" && key == "login") config.admin_login = value;
        else if (section == "admin" && key == "password") config.admin_password = value;
        // Секции account.* задают ограничения и разрешённые операции конкретного типа счёта.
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
    // Без заданных реквизитов первого администратора приложение не должно стартовать с небезопасными значениями.
    if (config.admin_login.empty() || config.admin_password.empty() || config.admin_password == "CHANGE_ME_BEFORE_FIRST_START")
        throw std::runtime_error("Задайте admin.login и admin.password в конфигурационном файле.");
    const auto& admin_password = config.admin_password;
    // Пароль первого администратора должен включать длину, оба регистра, цифру и спецсимвол.
    if (admin_password.size() < 8 || !std::any_of(admin_password.begin(), admin_password.end(), [](unsigned char c){ return std::isupper(c); }) || !std::any_of(admin_password.begin(), admin_password.end(), [](unsigned char c){ return std::islower(c); }) || !std::any_of(admin_password.begin(), admin_password.end(), [](unsigned char c){ return std::isdigit(c); }) || !std::any_of(admin_password.begin(), admin_password.end(), [](unsigned char c){ return !std::isalnum(c); }))
        throw std::runtime_error("Пароль первого администратора должен содержать минимум 8 символов, верхний и нижний регистр, цифру и спецсимвол.");
    // Проверка бизнес-лимитов исключает отрицательные значения перед записью настроек в БД.
    for (const auto& [code, p] : config.account_policies) {
        if (p.max_operation_rub < 0 || p.daily_withdrawal_rub < 0 || p.daily_transfer_rub < 0)
            throw std::runtime_error("Лимиты типа счёта не могут быть отрицательными: " + code);
    }
    return config;
}
