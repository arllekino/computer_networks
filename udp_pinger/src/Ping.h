#pragma once

#include <iomanip>
#include <map>
#include <optional>
#include <random>
#include <sstream>
#include <vector>

#include <sys/time.h>

#include "../../common/Network.h"

struct PingConfig
{
    int count = 10;
    int timeoutMs = 1000;
    int intervalMs = 1000;
    int deadMs = 3000;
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
                count = Net::Number(argv[i], 1, 1000000);
            }
            else if (option == "--timeout-ms")
            {
                timeoutMs = Net::Number(argv[i], 1, 60000);
            }
            else if (option == "--interval-ms")
            {
                intervalMs = Net::Number(argv[i], 1, 60000);
            }
            else if (option == "--dead-ms")
            {
                deadMs = Net::Number(argv[i], 1, 3600000);
            }
            else if (option == "--loss")
            {
                loss = Net::Number(argv[i], 0, 100);
            }
            else if (option == "--delay-ms")
            {
                delayMs = Net::Number(argv[i], 0, 10000);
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
        return uint64_t(now.tv_sec) * 1000 + now.tv_usec / 1000;
    }
};

inline void PauseUntil(Net::Clock::time_point deadline)
{
    while (!Net::stopped && Net::Clock::now() < deadline)
    {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Net::Clock::now()).count();
        poll(nullptr, 0, static_cast<int>(std::clamp<int64_t>(left, 1, 100)));
    }
}

class PingClient
{
public:
    void Run(const sockaddr_in& server, const PingConfig& config)
    {
        auto socket = Net::Create(SOCK_DGRAM);
        timeval timeout{config.timeoutMs / 1000, (config.timeoutMs % 1000) * 1000};
        if (setsockopt(socket.Get(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0)
        {
            throw Net::Error("setsockopt");
        }
        Net::NonBlocking(socket.Get());
        std::vector<double> rtts;
        int sent = 0;
        for (int sequence = 1; sequence <= config.count && !Net::stopped; ++sequence)
        {
            auto started = Net::Clock::now();
            std::string suffix = std::to_string(sequence) + " " + std::to_string(PingMessage::Timestamp());
            Net::SendDatagram(socket.Get(), server, (config.heartbeat ? "Heartbeat " : "Ping ") + suffix);
            ++sent;
            if (config.heartbeat)
            {
                std::cout << "Heartbeat " << suffix << std::endl;
            }
            else
            {
                bool received = false;
                auto deadline = started + std::chrono::milliseconds(config.timeoutMs);
                while (!Net::stopped && Net::Wait(socket.Get(), POLLIN, deadline))
                {
                    char bytes[2048];
                    sockaddr_in peer{};
                    socklen_t length = sizeof(peer);
                    ssize_t size
                        = recvfrom(socket.Get(), bytes, sizeof(bytes), 0, reinterpret_cast<sockaddr*>(&peer), &length);
                    if (size < 0)
                    {
                        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                        {
                            continue;
                        }
                        throw Net::Error("recvfrom");
                    }
                    std::string reply(bytes, static_cast<size_t>(size));
                    if (!Net::SamePeer(peer, server) || (reply != "PING " + suffix && reply != "Ping " + suffix))
                    {
                        continue;
                    }
                    double seconds = std::chrono::duration<double>(Net::Clock::now() - started).count();
                    rtts.push_back(seconds);
                    std::cout << std::fixed << std::setprecision(6) << "Ответ от сервера: " << reply
                              << ", RTT = " << seconds << " сек" << std::endl;
                    received = true;
                    break;
                }
                if (!received)
                {
                    std::cout << "Request timed out (seq=" << sequence << ")" << std::endl;
                }
            }
            if (sequence != config.count)
            {
                PauseUntil(started + std::chrono::milliseconds(config.intervalMs));
            }
        }
        if (config.heartbeat)
        {
            return;
        }
        std::cout << "--- Статистика ping ---\nОтправлено: " << sent << ", Получено: " << rtts.size()
                  << ", Потеряно: " << sent - rtts.size() << " (" << (sent ? 100.0 * (sent - rtts.size()) / sent : 0)
                  << "%)\n";
        if (!rtts.empty())
        {
            double total = 0;
            for (double value : rtts)
            {
                total += value;
            }
            std::cout << "RTT: мин = " << *std::min_element(rtts.begin(), rtts.end())
                      << "с, макс = " << *std::max_element(rtts.begin(), rtts.end())
                      << "с, средн = " << total / rtts.size() << "с\n";
        }
    }
};

class PingServer
{
public:
    void Run(int port, const PingConfig& config)
    {
        auto socket = Net::Create(SOCK_DGRAM);
        Net::Bind(socket.Get(), port);
        Net::NonBlocking(socket.Get());
        std::mt19937 random(config.seed);
        std::map<std::string, Client> clients;
        struct Reply
        {
            Net::Clock::time_point due;
            sockaddr_in peer;
            std::string text;
        };
        std::vector<Reply> pending;
        std::cout << (config.heartbeat ? "Heartbeat" : "UDP echo") << " server port=" << port << std::endl;
        while (!Net::stopped)
        {
            auto now = Net::Clock::now();
            for (auto& [peer, client] : clients)
            {
                if (!client.dead && now - client.last >= std::chrono::milliseconds(config.deadMs))
                {
                    client.dead = true;
                    std::cout << "DEAD " << peer << ": нет пульса " << config.deadMs << " ms" << std::endl;
                }
            }
            for (auto it = pending.begin(); it != pending.end();)
            {
                if (it->due <= now)
                {
                    Net::SendDatagram(socket.Get(), it->peer, it->text);
                    it = pending.erase(it);
                }
                else
                {
                    ++it;
                }
            }
            if (!Net::Wait(socket.Get(), POLLIN, now + std::chrono::milliseconds(10)))
            {
                continue;
            }
            char bytes[2048];
            sockaddr_in peer{};
            socklen_t length = sizeof(peer);
            ssize_t size = recvfrom(socket.Get(), bytes, sizeof(bytes), 0, reinterpret_cast<sockaddr*>(&peer), &length);
            if (size < 0)
            {
                if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                {
                    continue;
                }
                throw Net::Error("recvfrom");
            }
            auto message = PingMessage::Parse(std::string(bytes, static_cast<size_t>(size)));
            if (!message || message->kind != (config.heartbeat ? "Heartbeat" : "Ping"))
            {
                continue;
            }
            if (std::uniform_int_distribution<int>(0, 99)(random) < config.loss)
            {
                std::cout << "DROP seq=" << message->sequence << std::endl;
                continue;
            }
            if (config.heartbeat)
            {
                std::string key = Net::Peer(peer);
                if (!clients.count(key) && clients.size() >= 1024)
                {
                    for (auto it = clients.begin(); it != clients.end();)
                    {
                        if (it->second.dead)
                        {
                            it = clients.erase(it);
                        }
                        else
                        {
                            ++it;
                        }
                    }
                    if (clients.size() >= 1024)
                    {
                        continue;
                    }
                }
                auto found = clients.find(key);
                if (found != clients.end() && message->sequence <= found->second.sequence)
                {
                    continue;
                }
                if (found == clients.end() || found->second.dead)
                {
                    std::cout << "ALIVE " << key << std::endl;
                }
                double gap = found == clients.end()
                                 ? 0
                                 : std::chrono::duration<double>(Net::Clock::now() - found->second.last).count();
                clients[key] = {Net::Clock::now(), message->sequence, false};
                std::cout << "Heartbeat " << key << " seq=" << message->sequence << " gap=" << gap << "s" << std::endl;
            }
            else
            {
                if (pending.size() >= 4096)
                {
                    continue;
                }
                pending.push_back(
                    {Net::Clock::now() + std::chrono::milliseconds(config.delayMs), peer,
                     "PING " + std::to_string(message->sequence) + " " + std::to_string(message->timestamp)});
            }
        }
    }

private:
    struct Client
    {
        Net::Clock::time_point last;
        uint64_t sequence;
        bool dead;
    };
};
