#pragma once

#include "Network.h"
#include <optional>
#include <sstream>
#include <sys/time.h>

struct PingMessage
{
    std::string kind;
    uint64_t sequence;
    uint64_t timestamp;

    static std::optional<PingMessage> Parse(const std::string& text)
    {
        std::istringstream stream(text);
        PingMessage message;
        std::string sequence, timestamp, extra;
        if (!(stream >> message.kind >> sequence >> timestamp) || (stream >> extra) || sequence.empty()
            || timestamp.empty() || sequence.find_first_not_of("0123456789") != std::string::npos
            || timestamp.find_first_not_of("0123456789") != std::string::npos)
        {
            return std::nullopt;
        }
        try
        {
            message.sequence = std::stoull(sequence);
            message.timestamp = std::stoull(timestamp);
        }
        catch (const std::exception&)
        {
            return std::nullopt;
        }
        if (!message.sequence)
        {
            return std::nullopt;
        }
        return message;
    }

    static uint64_t Timestamp()
    {
        timeval now{};
        if (gettimeofday(&now, nullptr) < 0)
        {
            throw Net::Error("gettimeofday");
        }
        return uint64_t(now.tv_sec) * Net::kMillisecondsPerSecond + now.tv_usec / Net::kMicrosecondsPerMillisecond;
    }
};
