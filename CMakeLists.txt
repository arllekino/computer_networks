cmake_minimum_required(VERSION 3.16)
project(computer_networks LANGUAGES C CXX)

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif ()

add_subdirectory(socket)
add_subdirectory(smtp)
add_subdirectory(webserver)
add_subdirectory(dns)
add_subdirectory(rdtp)
add_subdirectory(udp_pinger)
add_subdirectory(proxy)

include(CTest)
if (BUILD_TESTING)
    add_subdirectory(tests)
endif ()
