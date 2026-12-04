#pragma once
#include "config.hpp"

int read_database_version(const Config& config, bool read_only);
void run_database_migrations(const Config& config);
