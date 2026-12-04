#pragma once
#include "config.hpp"
#include "database.hpp"
// Запускает интерактивный терминал: авторизация, проверка роли и выполнение банковских сценариев.
void run_cli(const Config& config, Database& database);
