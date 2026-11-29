#pragma once

#include <optional>
#include <queue>
#include <random>
#include <vector>

#include "Network.h"
#include "Packet.h"
#include "RdtConfig.h"

class Channel
{
public:
    Channel(int fd, const RdtConfig& config)
        : m_fd(fd)
        , m_config(config)
        , m_random(config.seed)
    {
    }

    void Log(const std::string& text) const
    {
        if (m_config.debug)
        {
            std::cout << text << std::endl;
        }
    }

    void Send(const sockaddr_in& peer, const Packet& packet)
    {
        ++m_sent;
        std::string label
            = "type=" + std::to_string(static_cast<int>(packet.type)) + " seq=" + std::to_string(packet.sequence);
        if (Chance(m_config.loss))
        {
            ++m_dropped;
            Log("DROP " + label);
            return;
        }
        std::string bytes = packet.Encode();
        if (Chance(m_config.corrupt))
        {
            bytes.back() ^= 1;
            Log("CORRUPT " + label);
        }
        int delay = std::uniform_int_distribution<int>(0, m_config.delayMs)(m_random);
        m_pending.push({Net::Clock::now() + std::chrono::milliseconds(delay), peer, std::move(bytes)});
        Log("SEND " + label + " delay=" + std::to_string(delay) + "ms");
        Flush();
    }

    std::optional<std::pair<Packet, sockaddr_in>> Receive(Net::Clock::time_point deadline)
    {
        while (!Net::stopped && Net::Clock::now() < deadline)
        {
            Flush();
            auto wake = deadline;
            if (!m_pending.empty())
            {
                wake = std::min(wake, m_pending.top().due);
            }
            if (!Net::Wait(m_fd, POLLIN, wake))
            {
                continue;
            }
            char buffer[kReceiveBufferSize];
            sockaddr_in peer{};
            socklen_t length = sizeof(peer);
            ssize_t size = recvfrom(m_fd, buffer, sizeof(buffer), 0, reinterpret_cast<sockaddr*>(&peer), &length);
            if (size < 0)
            {
                if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                {
                    continue;
                }
                throw Net::Error("recvfrom");
            }
            auto packet = Packet::Decode(std::string(buffer, static_cast<size_t>(size)));
            if (!packet)
            {
                Log("IGNORE invalid/checksum");
                continue;
            }
            Log("RECV type=" + std::to_string(static_cast<int>(packet->type))
                + " seq=" + std::to_string(packet->sequence));
            return std::make_pair(std::move(*packet), peer);
        }
        Flush();
        return std::nullopt;
    }

    void Statistics() const
    {
        std::cout << "Датаграмм отправлено (с повторами): " << m_sent << ", симулировано потерь: " << m_dropped << " ("
                  << (m_sent ? static_cast<double>(Net::kPercentScale) * m_dropped / m_sent : 0) << "%)\n";
    }

private:
    static constexpr size_t kReceiveBufferSize = 2048;

    struct Pending
    {
        Net::Clock::time_point due;
        sockaddr_in peer;
        std::string bytes;
        bool operator<(const Pending& other) const
        {
            return due > other.due;
        }
    };

    bool Chance(int percent)
    {
        return std::uniform_int_distribution<int>(0, Net::kPercentScale - 1)(m_random) < percent;
    }

    void Flush()
    {
        while (!m_pending.empty() && m_pending.top().due <= Net::Clock::now())
        {
            const auto& packet = m_pending.top();
            Net::SendDatagram(m_fd, packet.peer, packet.bytes);
            m_pending.pop();
        }
    }

    int m_fd;
    RdtConfig m_config;
    std::mt19937 m_random;
    std::priority_queue<Pending> m_pending;
    uint64_t m_sent = 0;
    uint64_t m_dropped = 0;
};
