#pragma once

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include "Channel.h"

class Receiver
{
public:
    Receiver(const RdtConfig& config, int port)
        : m_config(config)
        , m_socket(Net::Create(SOCK_DGRAM))
        , m_channel(m_socket.Get(), config)
    {
        Net::Bind(m_socket.Get(), port);
    }

    void Run(const std::string& path)
    {
        // A partial transfer never replaces an existing destination.
        std::string partial = path + ".part." + std::to_string(getpid());
        struct Cleanup
        {
            std::string path;
            ~Cleanup()
            {
                std::error_code error;
                std::filesystem::remove(path, error);
            }
        } cleanup{partial};
        std::ofstream output;
        sockaddr_in peer{};
        uint32_t session = 0;
        uint32_t base = 0;
        uint64_t size = 0;
        uint64_t count = 0;
        uint64_t written = 0;
        int window = 0;
        bool active = false;
        bool complete = false;
        std::map<uint32_t, std::string> buffered;
        auto deadline = Net::Clock::now() + std::chrono::milliseconds(m_config.idleMs);
        std::cout << "Ожидание START" << std::endl;
        while (!Net::stopped)
        {
            auto message = m_channel.Receive(deadline);
            if (!message)
            {
                if (complete)
                {
                    break;
                }
                throw std::runtime_error("Тайм-аут получателя: файл не завершён");
            }
            auto& [packet, source] = *message;
            if (!active)
            {
                if (packet.type != PacketType::Start || packet.sequence != 0)
                {
                    continue;
                }
                std::istringstream metadata(packet.payload);
                std::string extra;
                if (!(metadata >> size >> window) || (metadata >> extra) || window < 1 || window > 1024
                    || size > uint64_t(std::numeric_limits<uint32_t>::max() - 1) * Packet::kPayloadSize)
                {
                    continue;
                }
                count = (size + Packet::kPayloadSize - 1) / Packet::kPayloadSize;
                output.open(partial, std::ios::binary | std::ios::trunc);
                if (!output)
                {
                    throw std::runtime_error("Не удалось создать " + partial);
                }
                peer = source;
                session = packet.session;
                active = true;
                std::cout << "START: " << size << " байт, window=" << window << std::endl;
            }
            if (!Net::SamePeer(peer, source) || packet.session != session)
            {
                continue;
            }
            bool valid = false;
            if (packet.type == PacketType::Start && !complete && packet.sequence == 0
                && packet.payload == std::to_string(size) + " " + std::to_string(window))
            {
                m_channel.Send(peer, {PacketType::StartAck, session, 0, {}});
                valid = true;
            }
            else if (packet.type == PacketType::Data && !complete && packet.sequence < count)
            {
                size_t expected = static_cast<size_t>(
                    std::min<uint64_t>(Packet::kPayloadSize, size - uint64_t(packet.sequence) * Packet::kPayloadSize));
                if (packet.payload.size() != expected)
                {
                    continue;
                }
                if (packet.sequence < base)
                {
                    m_channel.Send(peer, {PacketType::Ack, session, packet.sequence, {}});
                    valid = true;
                }
                else if (uint64_t(packet.sequence) < uint64_t(base) + window)
                {
                    buffered.emplace(packet.sequence, packet.payload);
                    while (buffered.count(base))
                    {
                        const auto& bytes = buffered.at(base);
                        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                        if (!output)
                        {
                            throw std::runtime_error("Ошибка записи файла");
                        }
                        written += bytes.size();
                        buffered.erase(base++);
                    }
                    m_channel.Send(peer, {PacketType::Ack, session, packet.sequence, {}});
                    valid = true;
                    m_channel.Log("WINDOW base=" + std::to_string(base));
                }
            }
            else if (packet.type == PacketType::Fin && packet.sequence == count && packet.payload.empty()
                     && base == count && written == size)
            {
                if (!complete)
                {
                    output.close();
                    if (!output)
                    {
                        throw std::runtime_error("Ошибка закрытия файла");
                    }
                    std::filesystem::rename(partial, path);
                    complete = true;
                    std::cout << "Файл сохранён: " << written << " байт" << std::endl;
                }
                m_channel.Send(peer, {PacketType::FinAck, session, packet.sequence, {}});
                valid = true;
            }
            if (valid)
            {
                deadline
                    = Net::Clock::now() + std::chrono::milliseconds(complete ? m_config.lingerMs : m_config.idleMs);
            }
        }
        if (!complete)
        {
            throw std::runtime_error("Приём прерван");
        }
        m_channel.Statistics();
    }

private:
    RdtConfig m_config;
    Net::Socket m_socket;
    Channel m_channel;
};
