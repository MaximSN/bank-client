#pragma once
#include <map>
#include <string>
#include <vector>

struct MenuItem {
    std::string label;
    std::string operation;
    std::string handler;
    std::vector<MenuItem> children;
};

using MenuConfig = std::map<std::string, std::vector<MenuItem>>;

MenuConfig parse_menu_json(const std::string& json);
