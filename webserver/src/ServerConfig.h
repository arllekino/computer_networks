#pragma once

#include <cstdint>
#include <string>

struct ServerConfig
{
    uint16_t port = 8080;
    std::string root = "www";
    int idleTimeoutSeconds = 15;
    int shutdownTimeoutSeconds = 5;
};
