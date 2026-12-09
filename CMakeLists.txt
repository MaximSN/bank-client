cmake_minimum_required(VERSION 3.20)
project(bank_client_lite VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(SQLite3 REQUIRED)
find_package(OpenSSL REQUIRED)

add_executable(bank-client-lite
    src/main.cpp
    src/config.cpp
    src/database.cpp
    src/auth.cpp
    src/bank_app.cpp
    src/menu.cpp
)

target_include_directories(bank-client-lite PRIVATE include)
target_link_libraries(bank-client-lite PRIVATE SQLite::SQLite3 OpenSSL::Crypto)

if(MSVC)
    target_compile_options(bank-client-lite PRIVATE /W4 /permissive-)
else()
    target_compile_options(bank-client-lite PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_custom_command(TARGET bank-client-lite POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:bank-client-lite>/data"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/config.example.ini"
        "$<TARGET_FILE_DIR:bank-client-lite>/bank-client.ini"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/data"
        "$<TARGET_FILE_DIR:bank-client-lite>/data"
    COMMAND ${CMAKE_COMMAND} -E chdir
        "$<TARGET_FILE_DIR:bank-client-lite>/data"
        ${CMAKE_COMMAND} -E tar xzf
        "${CMAKE_SOURCE_DIR}/data/bank-client-lite-data.tar.gz"
    COMMAND ${CMAKE_COMMAND} -E rm -f
        "$<TARGET_FILE_DIR:bank-client-lite>/data/bank-client-lite-data.tar.gz"
    WORKING_DIRECTORY "$<TARGET_FILE_DIR:bank-client-lite>"
)

install(TARGETS bank-client-lite RUNTIME DESTINATION bin)
