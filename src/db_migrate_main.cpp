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
        // Обходит аргументы командной строки и формирует параметры запуска утилиты.
        for (int i = 1; i < argc; ++i) {
            const std::string argument = argv[i];
            // Режим справки о версии не открывает базу и не изменяет данные.
            if (argument == "--version") {
                std::cout << "bank-client-db-migrate 0.1.0 (schema " << EXPECTED_DATABASE_VERSION << ")\n";
                return 0;
            }
            // Путь к INI можно явно переопределить аргументом командной строки.
            if (argument == "--config" && i + 1 < argc) {
                config_path = argv[++i];
            } else if (argument == "--check") {
                check_only = true;
            } else {
                throw std::runtime_error("Неизвестный аргумент: " + argument);
            }
        }

        const auto config = load_config(config_path);
        // Проверочный режим сверяет фактическую и ожидаемую версии и завершает работу без записи.
        if (check_only) {
            const int version = read_database_version(config, true);
            std::cout << "Версия базы данных: " << version << "\n";
            std::cout << "Ожидаемая версия: " << EXPECTED_DATABASE_VERSION << "\n";
            // Несовпадение версии означает, что приложение пока нельзя считать готовым к работе с этой БД.
            if (version != EXPECTED_DATABASE_VERSION)
                throw std::runtime_error("Версия базы данных не соответствует ожидаемой.");
            std::cout << "База данных актуальна. Изменения не вносились.\n";
            return 0;
        }

        // Запускает последовательное обновление схемы и синхронизацию INI с БД.
        run_database_migrations(config);
        const int version = read_database_version(config, true);
        std::cout << "Миграция завершена. Версия базы данных: " << version << "\n";
        return 0;
    // Ошибки миграции возвращаются вызывающей среде ненулевым кодом завершения.
    } catch (const std::exception& error) {
        std::cerr << "Ошибка: " << error.what() << '\n';
        return 1;
    }
}
