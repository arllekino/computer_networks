cmake_minimum_required(VERSION 3.16)
project(smtp_client LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif ()

if (APPLE AND NOT OPENSSL_ROOT_DIR)
    execute_process(
        COMMAND brew --prefix openssl@3
        OUTPUT_VARIABLE OPENSSL_ROOT_DIR
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
endif ()

find_package(OpenSSL 3 REQUIRED)

add_executable(smtp_client src/smtp_client.cpp)

target_compile_options(smtp_client PRIVATE -Wall -Wextra)
target_link_libraries(smtp_client PRIVATE OpenSSL::SSL OpenSSL::Crypto)
