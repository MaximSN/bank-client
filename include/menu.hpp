#pragma once
#include <string>
#include <vector>

// Узел дерева меню: группа содержит дочерние пункты, действие связывает права и обработчик.
struct MenuItem {
    std::string label;
    std::vector<std::string> operations;
    std::string handler;
    std::vector<MenuItem> children;
};

// Корневой список пунктов общего меню для всех ролей.
using MenuConfig = std::vector<MenuItem>;

// Преобразует JSON-настройку в дерево меню и проверяет структуру и обязательные поля.
MenuConfig parse_menu_json(const std::string& json);
