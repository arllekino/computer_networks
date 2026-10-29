cmake_minimum_required(VERSION 3.16)
project(webserver LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif ()

find_package(Threads REQUIRED)

add_executable(webserver src/webserver.cpp)

target_compile_options(webserver PRIVATE -Wall -Wextra)
target_link_libraries(webserver PRIVATE Threads::Threads)
