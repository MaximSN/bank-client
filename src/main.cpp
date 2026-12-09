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
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// Точка входа основного приложения: разбор аргументов, загрузка настроек и запуск CLI.
int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
#endif
    try {
        std::string config_path = "bank-client.ini";
        // Обрабатывает аргументы запуска до чтения конфигурации и открытия БД.
        for (int i = 1; i < argc; ++i) {
            const std::string argument = argv[i];
            // Запрос версии завершается без подключения к базе данных.
            if (argument == "--version") {
                std::cout << "bank-client-lite 0.1.0\n";
                return 0;
            }
            // Позволяет указать альтернативный файл конфигурации.
            if (argument == "--config" && i + 1 < argc) config_path = argv[++i];
            // Неизвестный параметр запуска считается ошибкой, а не игнорируется.
            else throw std::runtime_error("Неизвестный аргумент: " + argument);
        }
        const auto config = load_config(config_path);
        // Создаёт соединение с БД и проверяет, что схема соответствует версии приложения.
        Database database(config);
        // Передаёт управление интерактивному банковскому терминалу.
        run_cli(config, database);
        return 0;
    // Центральная обработка ошибок: сообщение выводится пользователю, подробность сохраняется в лог.
    } catch (const std::exception& error) {
        std::cerr << "Ошибка: " << error.what() << '\n';
        try { std::filesystem::create_directories("data"); std::ofstream log("data/bank-client-errors.log", std::ios::app); if (log) { const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()); log << std::ctime(&now) << "ERROR: " << error.what() << '\n'; } } catch (...) {}
        return 1;
    }
}
