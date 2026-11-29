#pragma once

#include "Network.h"

struct ProxyConfig
{
    static constexpr int kDefaultPort = 8888;
    static constexpr int kDefaultWorkers = 8;
    static constexpr int kDefaultTimeoutMs = 5000;
    static constexpr int kDefaultTtlSeconds = 60;
    static constexpr int kMaxWorkers = 64;
    static constexpr int kMinTimeoutMs = 10;
    static constexpr int kMaxTimeoutMs = 60000;
    static constexpr int kMaxTtlSeconds = 86400;

    int port = kDefaultPort;
    int workers = kDefaultWorkers;
    int timeoutMs = kDefaultTimeoutMs;
    int ttl = kDefaultTtlSeconds;
    std::string cache = "cache";

    void Parse(int argc, char** argv)
    {
        if (argc > 1)
        {
            port = Net::Number(argv[1], 1, Net::kMaxPort);
        }
        for (int i = 2; i < argc; ++i)
        {
            std::string option = argv[i];
            if (++i == argc)
            {
                throw std::runtime_error("Нет значения для " + option);
            }
            if (option == "--workers")
            {
                workers = Net::Number(argv[i], 1, kMaxWorkers);
            }
            else if (option == "--timeout-ms")
            {
                timeoutMs = Net::Number(argv[i], kMinTimeoutMs, kMaxTimeoutMs);
            }
            else if (option == "--ttl")
            {
                ttl = Net::Number(argv[i], 0, kMaxTtlSeconds);
            }
            else if (option == "--cache")
            {
                cache = argv[i];
            }
            else
            {
                throw std::runtime_error("Неизвестный параметр: " + option);
            }
        }
    }
};
