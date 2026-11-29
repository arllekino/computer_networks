#pragma once

#include <filesystem>
#include <iomanip>

#include <fstream>
#include <map>

#include "Channel.h"

class Sender
{
public:
    Sender(const RdtConfig& config, const sockaddr_in& peer)
        : m_config(config)
        , m_peer(peer)
        , m_socket(Net::Create(SOCK_DGRAM))
        , m_channel(m_socket.Get(), config)
        , m_session(std::random_device{}())
    {
    }

    void Run(const std::string& path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
            throw std::runtime_error("Не удалось открыть " + path);
        }
        uint64_t size = std::filesystem::file_size(path);
        uint64_t count = (size + Packet::kPayloadSize - 1) / Packet::kPayloadSize;
        if (count > std::numeric_limits<uint32_t>::max() - 1)
        {
            throw std::runtime_error("Файл слишком большой для 32-битной нумерации");
        }

        auto started = Net::Clock::now();
        Exchange({PacketType::Start, m_session, 0, std::to_string(size) + " " + std::to_string(m_config.window)},
                 PacketType::StartAck);
        std::cout << "START: " << size << " байт, " << count << " пакетов, SR window=" << m_config.window << std::endl;

        WindowState state;
        while (state.base < count && !Net::stopped)
        {
            FillWindow(input, size, count, state);
            ReceiveAcknowledgement(state);
            AdvanceWindow(state);
            ReportProgress(size, state);
        }

        if (Net::stopped)
        {
            throw std::runtime_error("Передача прервана");
        }
        Exchange({PacketType::Fin, m_session, static_cast<uint32_t>(count), {}}, PacketType::FinAck);
        double seconds = std::chrono::duration<double>(Net::Clock::now() - started).count();
        std::cout << std::fixed << std::setprecision(kStatisticsPrecision) << "Готово: " << size << " байт за "
                  << seconds << " с, " << size / seconds / Net::kKiB << " KiB/s, повторов DATA: " << m_retransmissions
                  << '\n';
        m_channel.Statistics();
    }

private:
    static constexpr int kProgressStep = 10;
    static constexpr int kStatisticsPrecision = 3;

    struct Flight
    {
        Packet packet;
        Net::Clock::time_point sent;
        int attempts;
        bool acked;
    };

    struct WindowState
    {
        uint32_t base = 0;
        uint32_t next = 0;
        uint64_t acknowledged = 0;
        int lastProgress = -1;
        std::map<uint32_t, Flight> window;
    };

    void FillWindow(std::ifstream& input, uint64_t size, uint64_t count, WindowState& state)
    {
        while (state.next < count && state.next - state.base < static_cast<uint32_t>(m_config.window))
        {
            std::string payload(Packet::kPayloadSize, '\0');
            size_t expected = static_cast<size_t>(
                std::min<uint64_t>(Packet::kPayloadSize, size - uint64_t(state.next) * Packet::kPayloadSize));
            input.read(payload.data(), static_cast<std::streamsize>(expected));
            if (static_cast<size_t>(input.gcount()) != expected)
            {
                throw std::runtime_error("Ошибка чтения файла");
            }
            payload.resize(expected);
            Flight flight{{PacketType::Data, m_session, state.next, std::move(payload)}, {}, 0, false};
            Transmit(flight);
            state.window.emplace(state.next++, std::move(flight));
        }
    }
    void ReceiveAcknowledgement(WindowState& state)
    {
        auto deadline = Net::Clock::now() + std::chrono::milliseconds(m_config.timeoutMs);
        for (auto& [sequence, flight] : state.window)
        {
            if (!flight.acked)
            {
                deadline = std::min(deadline, flight.sent + std::chrono::milliseconds(m_config.timeoutMs));
            }
        }
        auto reply = m_channel.Receive(deadline);
        if (reply && Net::SamePeer(reply->second, m_peer) && reply->first.session == m_session
            && reply->first.type == PacketType::Ack && reply->first.payload.empty())
        {
            auto found = state.window.find(reply->first.sequence);
            if (found != state.window.end() && !found->second.acked)
            {
                found->second.acked = true;
                state.acknowledged += found->second.packet.payload.size();
                m_channel.Log("ACK seq=" + std::to_string(found->first));
            }
        }
    }
    void AdvanceWindow(WindowState& state)
    {
        while (!state.window.empty() && state.window.begin()->second.acked)
        {
            state.window.erase(state.window.begin());
            ++state.base;
        }
        for (auto& [sequence, flight] : state.window)
        {
            if (!flight.acked && Net::Clock::now() - flight.sent >= std::chrono::milliseconds(m_config.timeoutMs))
            {
                m_channel.Log("TIMEOUT seq=" + std::to_string(sequence));
                ++m_retransmissions;
                Transmit(flight);
            }
        }
    }
    void ReportProgress(uint64_t size, WindowState& state)
    {
        int progress = size ? static_cast<int>(state.acknowledged * Net::kPercentScale / size) : Net::kPercentScale;
        if (progress / kProgressStep != state.lastProgress)
        {
            state.lastProgress = progress / kProgressStep;
            std::cout << "Прогресс: " << progress << "% (base=" << state.base << ")" << std::endl;
        }
    }

    void Transmit(Flight& flight)
    {
        if (++flight.attempts > m_config.retries)
        {
            throw std::runtime_error("Исчерпан лимит повторов seq=" + std::to_string(flight.packet.sequence));
        }
        m_channel.Send(m_peer, flight.packet);
        flight.sent = Net::Clock::now();
    }

    void Exchange(const Packet& packet, PacketType expected)
    {
        Flight flight{packet, {}, 0, false};
        while (!Net::stopped)
        {
            Transmit(flight);
            auto deadline = flight.sent + std::chrono::milliseconds(m_config.timeoutMs);
            while (Net::Clock::now() < deadline && !Net::stopped)
            {
                auto reply = m_channel.Receive(deadline);
                if (reply && Net::SamePeer(reply->second, m_peer) && reply->first.session == m_session
                    && reply->first.type == expected && reply->first.sequence == packet.sequence
                    && reply->first.payload.empty())
                {
                    return;
                }
            }
            m_channel.Log("TIMEOUT control");
        }
        throw std::runtime_error("Передача прервана");
    }

    RdtConfig m_config;
    sockaddr_in m_peer;
    Net::Socket m_socket;
    Channel m_channel;
    uint32_t m_session;
    uint64_t m_retransmissions = 0;
};
