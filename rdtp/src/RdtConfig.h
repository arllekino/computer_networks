#pragma once

#include "Network.h"
#include <random>

struct RdtConfig
{
    static constexpr int kDefaultTimeoutMs = 150;
    static constexpr int kDefaultIdleMs = 15000;
    static constexpr int kDefaultLingerMs = 3000;
    static constexpr int kDefaultWindow = 16;
    static constexpr int kDefaultAttempts = 100;
    static constexpr int kMaxDelayMs = 5000;
    static constexpr int kMinTimeoutMs = 10;
    static constexpr int kMaxTimeoutMs = 10000;
    static constexpr int kMinReceiverWaitMs = 100;
    static constexpr int kMaxIdleMs = 3600000;
    static constexpr int kMaxLingerMs = 60000;
    static constexpr int kMaxWindow = 1024;
    static constexpr int kMaxAttempts = 10000;

    int loss = 0;
    int delayMs = 0;
    int corrupt = 0;
    int timeoutMs = kDefaultTimeoutMs;
    int idleMs = kDefaultIdleMs;
    int lingerMs = kDefaultLingerMs;
    int window = kDefaultWindow;
    int retries = kDefaultAttempts;
    uint32_t seed = std::random_device{}();
    bool debug = false;

    void Parse(int argc, char** argv, int begin)
    {
        for (int i = begin; i < argc; ++i)
        {
            std::string option = argv[i];
            if (option == "-d")
            {
                debug = true;
                continue;
            }
            if (i + 1 == argc)
            {
                throw std::runtime_error("Нет значения для " + option);
            }
            std::string value = argv[++i];
            if (option == "--loss")
            {
                loss = Net::Number(value, 0, Net::kPercentScale);
            }
            else if (option == "--delay-ms")
            {
                delayMs = Net::Number(value, 0, kMaxDelayMs);
            }
            else if (option == "--corrupt")
            {
                corrupt = Net::Number(value, 0, Net::kPercentScale);
            }
            else if (option == "--timeout-ms")
            {
                timeoutMs = Net::Number(value, kMinTimeoutMs, kMaxTimeoutMs);
            }
            else if (option == "--idle-ms")
            {
                idleMs = Net::Number(value, kMinReceiverWaitMs, kMaxIdleMs);
            }
            else if (option == "--linger-ms")
            {
                lingerMs = Net::Number(value, kMinReceiverWaitMs, kMaxLingerMs);
            }
            else if (option == "--window")
            {
                window = Net::Number(value, 1, kMaxWindow);
            }
            else if (option == "--retries")
            {
                retries = Net::Number(value, 1, kMaxAttempts);
            }
            else if (option == "--seed")
            {
                seed = Net::Number(value, 0, std::numeric_limits<int>::max());
            }
            else
            {
                throw std::runtime_error("Неизвестный параметр: " + option);
            }
        }
    }
};
