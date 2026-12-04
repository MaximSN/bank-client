#include "menu.hpp"
#include <cctype>
#include <map>
#include <stdexcept>
#include <utility>

// Локальный JSON-парсер меню: используется без внешней библиотеки и не экспортирует внутренние типы.
namespace {
// Универсальное представление поддерживаемых JSON-значений для разбора дерева меню.
struct JsonValue {
    enum class Type { string, object, array, other } type{Type::other};
    std::string text;
    std::map<std::string, JsonValue> object;
    std::vector<JsonValue> array;
};

// Рекурсивный разборщик JSON с контролем позиции во входной строке и диагностикой ошибок.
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
        throw std::runtime_error("Некорректный JSON меню: ожидалась строка, объект или массив");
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

// Читает строковое поле объекта; отсутствующее поле трактуется как пустое.
std::string string_field(const JsonValue& value, const std::string& key) {
    const auto it = value.object.find(key);
    if (it == value.object.end()) return {};
    if (it->second.type != JsonValue::Type::string)
        throw std::runtime_error("Некорректное поле меню: " + key);
    return it->second.text;
}

// Проверяет структуру пункта: группа содержит children, действие — разрешения и обработчик.
MenuItem parse_item(const JsonValue& value) {
    if (value.type != JsonValue::Type::object)
        throw std::runtime_error("Элемент меню должен быть JSON-объектом");
    MenuItem item;
    item.label = string_field(value, "label");
    const auto operation = string_field(value, "operation");
    if (!operation.empty()) item.operations.push_back(operation);
    const auto operations = value.object.find("operations");
    if (operations != value.object.end()) {
        if (operations->second.type != JsonValue::Type::array)
            throw std::runtime_error("Поле operations должно быть массивом");
        for (const auto& entry : operations->second.array) {
            if (entry.type != JsonValue::Type::string || entry.text.empty())
                throw std::runtime_error("Каждый элемент operations должен быть непустой строкой");
            item.operations.push_back(entry.text);
        }
    }
    item.handler = string_field(value, "handler");
    const auto children = value.object.find("children");
    if (children != value.object.end()) {
        if (children->second.type != JsonValue::Type::array)
            throw std::runtime_error("Поле children должно быть массивом");
        for (const auto& child : children->second.array)
            item.children.push_back(parse_item(child));
    }
    if (item.label.empty()) throw std::runtime_error("У пункта меню отсутствует label");
    if (item.children.empty() && (item.operations.empty() || item.handler.empty()))
        throw std::runtime_error("Пункт меню должен содержать operation или operations и handler: " + item.label);
    if (!item.children.empty() && (!item.operations.empty() || !item.handler.empty()))
        throw std::runtime_error("Группа меню не должна содержать operation, operations или handler: " + item.label);
    return item;
}
}

// Проверяет, что корень меню — непустой массив, и рекурсивно строит конфигурацию для всех ролей.
MenuConfig parse_menu_json(const std::string& json) {
    const auto root = Parser(json).parse();
    if (root.type != JsonValue::Type::array)
        throw std::runtime_error("Корень JSON меню должен быть единым массивом пунктов");
    MenuConfig result;
    for (const auto& item : root.array) result.push_back(parse_item(item));
    if (result.empty()) throw std::runtime_error("Общее меню не может быть пустым");
    return result;
}
