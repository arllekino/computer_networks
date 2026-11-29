#pragma once

#include "Network.h"
#include <random>

struct PingConfig
{
    static constexpr int kDefaultCount = 10;
    static constexpr int kDefaultTimeoutMs = 1000;
    static constexpr int kDefaultIntervalMs = 1000;
    static constexpr int kDefaultDeadMs = 3000;
    static constexpr int kMaxCount = 1000000;
    static constexpr int kMaxTimeoutMs = 60000;
    static constexpr int kMaxIntervalMs = 60000;
    static constexpr int kMaxDeadMs = 3600000;
    static constexpr int kMaxDelayMs = 10000;
    static constexpr int kPauseIntervalMs = 100;
    static constexpr int kServerPollIntervalMs = 10;
    static constexpr size_t kReceiveBufferSize = 2048;
    static constexpr size_t kMaxClients = 1024;
    static constexpr size_t kMaxPendingReplies = 4096;
    static constexpr int kRttPrecision = 6;

    int count = kDefaultCount;
    int timeoutMs = kDefaultTimeoutMs;
    int intervalMs = kDefaultIntervalMs;
    int deadMs = kDefaultDeadMs;
    int loss = 0;
    int delayMs = 0;
    int seed = 1;
    bool heartbeat = false;

    void Parse(int argc, char** argv, int first)
    {
        for (int i = first; i < argc; ++i)
        {
            std::string option = argv[i];
            if (option == "--heartbeat")
            {
                heartbeat = true;
                continue;
            }
            if (++i == argc)
            {
                throw std::runtime_error("Нет значения для " + option);
            }
            if (option == "--count")
            {
                count = Net::Number(argv[i], 1, kMaxCount);
            }
            else if (option == "--timeout-ms")
            {
                timeoutMs = Net::Number(argv[i], 1, kMaxTimeoutMs);
            }
            else if (option == "--interval-ms")
            {
                intervalMs = Net::Number(argv[i], 1, kMaxIntervalMs);
            }
            else if (option == "--dead-ms")
            {
                deadMs = Net::Number(argv[i], 1, kMaxDeadMs);
            }
            else if (option == "--loss")
            {
                loss = Net::Number(argv[i], 0, Net::kPercentScale);
            }
            else if (option == "--delay-ms")
            {
                delayMs = Net::Number(argv[i], 0, kMaxDelayMs);
            }
            else if (option == "--seed")
            {
                seed = Net::Number(argv[i], 0, std::numeric_limits<int>::max());
            }
            else
            {
                throw std::runtime_error("Неизвестный параметр: " + option);
            }
        }
    }
};
