cmake_minimum_required(VERSION 3.20)
project(bank_client VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(SQLite3 REQUIRED)
find_package(OpenSSL REQUIRED)

add_executable(bank-client
    src/main.cpp
    src/config.cpp
    src/database.cpp
    src/auth.cpp
    src/bank_app.cpp
    src/menu.cpp
)

target_include_directories(bank-client PRIVATE include)
target_link_libraries(bank-client PRIVATE SQLite::SQLite3 OpenSSL::Crypto)

add_executable(bank-client-db-migrate
    src/db_migrate_main.cpp
    src/config.cpp
    src/database_migrations.cpp
    src/auth.cpp
)

target_include_directories(bank-client-db-migrate PRIVATE include)
target_link_libraries(bank-client-db-migrate PRIVATE SQLite::SQLite3 OpenSSL::Crypto)

if(MSVC)
    target_compile_options(bank-client PRIVATE /W4 /permissive-)
    target_compile_options(bank-client-db-migrate PRIVATE /W4 /permissive-)
else()
    target_compile_options(bank-client PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(bank-client-db-migrate PRIVATE -Wall -Wextra -Wpedantic)
endif()

install(TARGETS bank-client bank-client-db-migrate RUNTIME DESTINATION bin)
