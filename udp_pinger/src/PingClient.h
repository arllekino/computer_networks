#pragma once

#include <iomanip>
#include <vector>

#include "PingConfig.h"
#include "PingMessage.h"

class PingClient
{
public:
    void Run(const sockaddr_in& server, const PingConfig& config)
    {
        auto socket = Net::Create(SOCK_DGRAM);
        timeval timeout{config.timeoutMs / Net::kMillisecondsPerSecond,
                        (config.timeoutMs % Net::kMillisecondsPerSecond) * Net::kMicrosecondsPerMillisecond};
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
                    char bytes[PingConfig::kReceiveBufferSize];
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
                    std::cout << std::fixed << std::setprecision(PingConfig::kRttPrecision)
                              << "Ответ от сервера: " << reply << ", RTT = " << seconds << " сек" << std::endl;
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
                  << ", Потеряно: " << sent - rtts.size() << " ("
                  << (sent ? static_cast<double>(Net::kPercentScale) * (sent - rtts.size()) / sent : 0) << "%)\n";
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

private:
    static void PauseUntil(Net::Clock::time_point deadline)
    {
        while (!Net::stopped && Net::Clock::now() < deadline)
        {
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Net::Clock::now()).count();
            poll(nullptr, 0, static_cast<int>(std::clamp<int64_t>(left, 1, PingConfig::kPauseIntervalMs)));
        }
    }
};
