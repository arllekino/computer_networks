cmake_minimum_required(VERSION 3.16)
project(socket_programming LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif ()

find_package(Threads REQUIRED)

add_executable(client src/client.c)
target_compile_options(client PRIVATE -Wall -Wextra)
target_link_libraries(client PRIVATE Threads::Threads)

add_executable(server src/server.c)
target_compile_options(server PRIVATE -Wall -Wextra)
target_link_libraries(server PRIVATE Threads::Threads)
