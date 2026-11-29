#pragma once

#include "PingConfig.h"
#include "PingMessage.h"
#include <map>
#include <vector>

class PingServer
{
public:
    void Run(int port, const PingConfig& config)
    {
        auto socket = Net::Create(SOCK_DGRAM);
        Net::Bind(socket.Get(), port);
        Net::NonBlocking(socket.Get());
        std::mt19937 random(config.seed);
        m_clients.clear();
        m_pending.clear();
        std::cout << (config.heartbeat ? "Heartbeat" : "UDP echo") << " server port=" << port << std::endl;
        while (!Net::stopped)
        {
            CheckHeartbeatTimeouts(config.deadMs);
            FlushReplies(socket.Get());
            auto deadline = Net::Clock::now() + std::chrono::milliseconds(PingConfig::kServerPollIntervalMs);
            if (Net::Wait(socket.Get(), POLLIN, deadline))
            {
                ReceiveMessage(socket.Get(), config, random);
            }
        }
    }

private:
    struct Reply
    {
        Net::Clock::time_point due;
        sockaddr_in peer;
        std::string text;
    };

    struct Client
    {
        Net::Clock::time_point last;
        uint64_t sequence{};
        bool dead{};
    };

    void CheckHeartbeatTimeouts(int deadMs)
    {
        auto now = Net::Clock::now();
        for (auto& [peer, client] : m_clients)
        {
            if (!client.dead && now - client.last >= std::chrono::milliseconds(deadMs))
            {
                client.dead = true;
                std::cout << "DEAD " << peer << ": нет пульса " << deadMs << " ms" << std::endl;
            }
        }
    }

    void FlushReplies(int socketFd)
    {
        auto now = Net::Clock::now();
        for (auto it = m_pending.begin(); it != m_pending.end();)
        {
            if (it->due <= now)
            {
                Net::SendDatagram(socketFd, it->peer, it->text);
                it = m_pending.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void ReceiveMessage(int socketFd, const PingConfig& config, std::mt19937& random)
    {
        char bytes[PingConfig::kReceiveBufferSize];
        sockaddr_in peer{};
        socklen_t length = sizeof(peer);
        ssize_t size = recvfrom(socketFd, bytes, sizeof(bytes), 0, reinterpret_cast<sockaddr*>(&peer), &length);
        if (size < 0)
        {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
            {
                return;
            }
            throw Net::Error("recvfrom");
        }
        auto message = PingMessage::Parse(std::string(bytes, static_cast<size_t>(size)));
        if (!message || message->kind != (config.heartbeat ? "Heartbeat" : "Ping"))
        {
            return;
        }
        if (std::uniform_int_distribution<int>(0, Net::kPercentScale - 1)(random) < config.loss)
        {
            std::cout << "DROP seq=" << message->sequence << std::endl;
            return;
        }
        if (config.heartbeat)
        {
            HandleHeartbeat(peer, *message);
            return;
        }
        if (m_pending.size() >= PingConfig::kMaxPendingReplies)
        {
            return;
        }
        m_pending.push_back({Net::Clock::now() + std::chrono::milliseconds(config.delayMs), peer,
                             "PING " + std::to_string(message->sequence) + " " + std::to_string(message->timestamp)});
    }

    void HandleHeartbeat(const sockaddr_in& peer, const PingMessage& message)
    {
        std::string key = Net::Peer(peer);
        if (!m_clients.count(key) && m_clients.size() >= PingConfig::kMaxClients)
        {
            RemoveDeadClients();
            if (m_clients.size() >= PingConfig::kMaxClients)
            {
                return;
            }
        }
        auto found = m_clients.find(key);
        if (found != m_clients.end() && message.sequence <= found->second.sequence)
        {
            return;
        }
        if (found == m_clients.end() || found->second.dead)
        {
            std::cout << "ALIVE " << key << std::endl;
        }
        double gap = found == m_clients.end()
                         ? 0
                         : std::chrono::duration<double>(Net::Clock::now() - found->second.last).count();
        m_clients[key] = {Net::Clock::now(), message.sequence, false};
        std::cout << "Heartbeat " << key << " seq=" << message.sequence << " gap=" << gap << "s" << std::endl;
    }

    void RemoveDeadClients()
    {
        for (auto it = m_clients.begin(); it != m_clients.end();)
        {
            if (it->second.dead)
            {
                it = m_clients.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    std::map<std::string, Client> m_clients;
    std::vector<Reply> m_pending;
};
