#include "config.hpp"
#include "database.hpp"
#include "bank_app.hpp"
#include <iostream>
#include <fstream>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <string>
#include <stdexcept>

// Точка входа основного приложения: разбор аргументов, загрузка настроек и запуск CLI.
int main(int argc, char** argv) {
    try {
        std::string config_path = "bank-client.ini";
        for (int i = 1; i < argc; ++i) {
            const std::string argument = argv[i];
            if (argument == "--version") {
                std::cout << "bank-client 0.1.0\n";
                return 0;
            }
            if (argument == "--config" && i + 1 < argc) config_path = argv[++i];
            else throw std::runtime_error("Неизвестный аргумент: " + argument);
        }
        const auto config = load_config(config_path);
        Database database(config);
        run_cli(config, database);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Ошибка: " << error.what() << '\n';
        try { std::filesystem::create_directories("data"); std::ofstream log("data/bank-client-errors.log", std::ios::app); if (log) { const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()); log << std::ctime(&now) << "ERROR: " << error.what() << '\n'; } } catch (...) {}
        return 1;
    }
}
