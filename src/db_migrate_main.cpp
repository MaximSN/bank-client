#include "config.hpp"
#include "database_migrations.hpp"
#include "database_version.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

// CLI-утилита миграции: поддерживает вывод версии, безопасную проверку и применение изменений.
int main(int argc, char** argv) {
    try {
        std::string config_path = "bank-client.ini";
        bool check_only = false;
        for (int i = 1; i < argc; ++i) {
            const std::string argument = argv[i];
            if (argument == "--version") {
                std::cout << "bank-client-db-migrate 0.1.0 (schema " << EXPECTED_DATABASE_VERSION << ")\n";
                return 0;
            }
            if (argument == "--config" && i + 1 < argc) {
                config_path = argv[++i];
            } else if (argument == "--check") {
                check_only = true;
            } else {
                throw std::runtime_error("Неизвестный аргумент: " + argument);
            }
        }

        const auto config = load_config(config_path);
        if (check_only) {
            const int version = read_database_version(config, true);
            std::cout << "Версия базы данных: " << version << "\n";
            std::cout << "Ожидаемая версия: " << EXPECTED_DATABASE_VERSION << "\n";
            if (version != EXPECTED_DATABASE_VERSION)
                throw std::runtime_error("Версия базы данных не соответствует ожидаемой.");
            std::cout << "База данных актуальна. Изменения не вносились.\n";
            return 0;
        }

        run_database_migrations(config);
        const int version = read_database_version(config, true);
        std::cout << "Миграция завершена. Версия базы данных: " << version << "\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Ошибка: " << error.what() << '\n';
        return 1;
    }
}
