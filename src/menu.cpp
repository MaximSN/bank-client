#include "menu.hpp"
#include <cctype>
#include <stdexcept>
#include <utility>

namespace {
struct JsonValue {
    enum class Type { string, object, array, other } type{Type::other};
    std::string text;
    std::map<std::string, JsonValue> object;
    std::vector<JsonValue> array;
};

class Parser {
    const std::string& input_;
    std::size_t pos_{0};

    void whitespace() {
        while (pos_ < input_.size() && std::isspace(static_cast<unsigned char>(input_[pos_]))) ++pos_;
    }

    char peek() {
        whitespace();
        return pos_ < input_.size() ? input_[pos_] : '\0';
    }

    void expect(char expected) {
        whitespace();
        if (pos_ >= input_.size() || input_[pos_] != expected)
            throw std::runtime_error("Некорректный JSON меню: ожидался символ " + std::string(1, expected));
        ++pos_;
    }

    std::string parse_string() {
        expect('"');
        std::string result;
        while (pos_ < input_.size()) {
            const char c = input_[pos_++];
            if (c == '"') return result;
            if (static_cast<unsigned char>(c) < 0x20)
                throw std::runtime_error("Некорректный JSON меню: управляющий символ в строке");
            if (c != '\\') {
                result.push_back(c);
                continue;
            }
            if (pos_ >= input_.size()) break;
            const char escaped = input_[pos_++];
            switch (escaped) {
                case '"': result.push_back('"'); break;
                case '\\': result.push_back('\\'); break;
                case '/': result.push_back('/'); break;
                case 'b': result.push_back('\b'); break;
                case 'f': result.push_back('\f'); break;
                case 'n': result.push_back('\n'); break;
                case 'r': result.push_back('\r'); break;
                case 't': result.push_back('\t'); break;
                default: throw std::runtime_error("Некорректный JSON меню: неподдерживаемая escape-последовательность");
            }
        }
        throw std::runtime_error("Некорректный JSON меню: незакрытая строка");
    }

    JsonValue parse_value() {
        const char c = peek();
        if (c == '"') {
            JsonValue value;
            value.type = JsonValue::Type::string;
            value.text = parse_string();
            return value;
        }
        if (c == '{') {
            JsonValue value;
            value.type = JsonValue::Type::object;
            expect('{');
            if (peek() == '}') { expect('}'); return value; }
            for (;;) {
                if (peek() != '"') throw std::runtime_error("Некорректный JSON меню: ожидалось имя поля");
                auto key = parse_string();
                expect(':');
                if (!value.object.emplace(std::move(key), parse_value()).second)
                    throw std::runtime_error("Некорректный JSON меню: повторяющееся поле");
                if (peek() == '}') { expect('}'); return value; }
                expect(',');
            }
        }
        if (c == '[') {
            JsonValue value;
            value.type = JsonValue::Type::array;
            expect('[');
            if (peek() == ']') { expect(']'); return value; }
            for (;;) {
                value.array.push_back(parse_value());
                if (peek() == ']') { expect(']'); return value; }
                expect(',');
            }
        }
        JsonValue value;
        value.type = JsonValue::Type::other;
        while (pos_ < input_.size() && input_[pos_] != ',' && input_[pos_] != ']' &&
               input_[pos_] != '}' && !std::isspace(static_cast<unsigned char>(input_[pos_]))) ++pos_;
        if (value.text.empty() && pos_ == 0) throw std::runtime_error("Некорректный JSON меню");
        return value;
    }

public:
    explicit Parser(const std::string& input) : input_(input) {}

    JsonValue parse() {
        auto result = parse_value();
        whitespace();
        if (pos_ != input_.size()) throw std::runtime_error("Некорректный JSON меню: лишние данные в конце");
        return result;
    }
};

std::string string_field(const JsonValue& value, const std::string& key) {
    const auto it = value.object.find(key);
    if (it == value.object.end()) return {};
    if (it->second.type != JsonValue::Type::string)
        throw std::runtime_error("Некорректное поле меню: " + key);
    return it->second.text;
}

MenuItem parse_item(const JsonValue& value) {
    if (value.type != JsonValue::Type::object)
        throw std::runtime_error("Элемент меню должен быть JSON-объектом");
    MenuItem item;
    item.label = string_field(value, "label");
    item.operation = string_field(value, "operation");
    item.handler = string_field(value, "handler");
    const auto children = value.object.find("children");
    if (children != value.object.end()) {
        if (children->second.type != JsonValue::Type::array)
            throw std::runtime_error("Поле children должно быть массивом");
        for (const auto& child : children->second.array)
            item.children.push_back(parse_item(child));
    }
    if (item.label.empty()) throw std::runtime_error("У пункта меню отсутствует label");
    if (item.children.empty() && (item.operation.empty() || item.handler.empty()))
        throw std::runtime_error("Пункт меню должен содержать operation и handler: " + item.label);
    if (!item.children.empty() && (!item.operation.empty() || !item.handler.empty()))
        throw std::runtime_error("Группа меню не должна содержать operation или handler: " + item.label);
    return item;
}
}

MenuConfig parse_menu_json(const std::string& json) {
    const auto root = Parser(json).parse();
    if (root.type != JsonValue::Type::object)
        throw std::runtime_error("Корень JSON меню должен быть объектом");
    MenuConfig result;
    for (const auto& [role, value] : root.object) {
        if (role != "client" && role != "employee" && role != "admin")
            throw std::runtime_error("Неизвестная роль в JSON меню: " + role);
        if (value.type != JsonValue::Type::array)
            throw std::runtime_error("Меню роли должно быть массивом: " + role);
        auto& items = result[role];
        for (const auto& item : value.array) items.push_back(parse_item(item));
        if (items.empty()) throw std::runtime_error("Меню роли не может быть пустым: " + role);
    }
    for (const auto& role : {"client", "employee", "admin"})
        if (result.find(role) == result.end())
            throw std::runtime_error("В JSON меню отсутствует роль: " + std::string(role));
    return result;
}
