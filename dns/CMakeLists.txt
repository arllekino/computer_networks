cmake_minimum_required(VERSION 3.16)
project(dns_resolver LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif ()

add_executable(dns_resolver src/dns_resolver.cpp)

target_compile_options(dns_resolver PRIVATE -Wall -Wextra)
