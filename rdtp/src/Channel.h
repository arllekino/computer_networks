#pragma once

#include <optional>
#include <queue>
#include <random>
#include <vector>

#include "Network.h"
#include "Packet.h"

struct RdtConfig
{
    int loss = 0;
    int delayMs = 0;
    int corrupt = 0;
    int timeoutMs = 150;
    int idleMs = 15000;
    int lingerMs = 3000;
    int window = 16;
    int retries = 100;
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
                loss = Net::Number(value, 0, 100);
            }
            else if (option == "--delay-ms")
            {
                delayMs = Net::Number(value, 0, 5000);
            }
            else if (option == "--corrupt")
            {
                corrupt = Net::Number(value, 0, 100);
            }
            else if (option == "--timeout-ms")
            {
                timeoutMs = Net::Number(value, 10, 10000);
            }
            else if (option == "--idle-ms")
            {
                idleMs = Net::Number(value, 100, 3600000);
            }
            else if (option == "--linger-ms")
            {
                lingerMs = Net::Number(value, 100, 60000);
            }
            else if (option == "--window")
            {
                window = Net::Number(value, 1, 1024);
            }
            else if (option == "--retries")
            {
                retries = Net::Number(value, 1, 10000);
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
            char buffer[2048];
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
                  << (m_sent ? 100.0 * m_dropped / m_sent : 0) << "%)\n";
    }

private:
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
        return std::uniform_int_distribution<int>(0, 99)(m_random) < percent;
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
