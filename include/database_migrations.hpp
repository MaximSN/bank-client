#pragma once
#include "config.hpp"

// Читает номер схемы; режим read_only не допускает изменения файла базы.
int read_database_version(const Config& config, bool read_only);
// Последовательно обновляет схему до поддерживаемой версии и синхронизирует конфигурацию.
void run_database_migrations(const Config& config);
