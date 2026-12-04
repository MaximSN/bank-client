#pragma once
#include <string>
#include <vector>

// Узел дерева меню: группа содержит дочерние пункты, действие связывает права и обработчик.
struct MenuItem {
    // Название пункта, видимое в консольном меню.
    std::string label;
    // Права, необходимые для показа и запуска действия.
    std::vector<std::string> operations;
    // Имя обработчика, связывающее конфигурацию с кодом бизнес-операции.
    std::string handler;
    // Дочерние элементы вложенной группы меню.
    std::vector<MenuItem> children;
};

// Корневой список пунктов общего меню для всех ролей.
using MenuConfig = std::vector<MenuItem>;

// Преобразует JSON-настройку в дерево меню и проверяет структуру и обязательные поля.
MenuConfig parse_menu_json(const std::string& json);
