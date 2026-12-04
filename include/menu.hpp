#pragma once
#include <string>
#include <vector>

struct MenuItem {
    std::string label;
    std::vector<std::string> operations;
    std::string handler;
    std::vector<MenuItem> children;
};

using MenuConfig = std::vector<MenuItem>;

MenuConfig parse_menu_json(const std::string& json);
