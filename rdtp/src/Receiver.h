#pragma once

#include <sstream>

#include <map>

#include "Channel.h"
#include "ReceivedFile.h"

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
        ReceivedFile output(path);
        Session session;
        auto deadline = Net::Clock::now() + std::chrono::milliseconds(m_config.idleMs);
        std::cout << "Ожидание START" << std::endl;
        while (!Net::stopped)
        {
            auto message = m_channel.Receive(deadline);
            if (!message)
            {
                if (session.complete)
                {
                    break;
                }
                throw std::runtime_error("Тайм-аут получателя: файл не завершён");
            }
            auto& [packet, source] = *message;
            if (!session.active && !StartSession(packet, source, session, output))
            {
                continue;
            }
            if (!Net::SamePeer(session.peer, source) || packet.session != session.id)
            {
                continue;
            }
            if (HandlePacket(packet, session, output))
            {
                int waitMs = session.complete ? m_config.lingerMs : m_config.idleMs;
                deadline = Net::Clock::now() + std::chrono::milliseconds(waitMs);
            }
        }
        if (!session.complete)
        {
            throw std::runtime_error("Приём прерван");
        }
        m_channel.Statistics();
    }

private:
    struct Session
    {
        sockaddr_in peer{};
        uint32_t id = 0;
        uint32_t base = 0;
        uint64_t size = 0;
        uint64_t count = 0;
        uint64_t written = 0;
        int window = 0;
        bool active = false;
        bool complete = false;
        std::map<uint32_t, std::string> buffered;
    };

    bool StartSession(const Packet& packet, const sockaddr_in& source, Session& session, ReceivedFile& output)
    {
        if (packet.type != PacketType::Start || packet.sequence != 0)
        {
            return false;
        }
        std::istringstream metadata(packet.payload);
        std::string extra;
        if (!(metadata >> session.size >> session.window) || (metadata >> extra) || session.window < 1
            || session.window > RdtConfig::kMaxWindow
            || session.size > uint64_t(std::numeric_limits<uint32_t>::max() - 1) * Packet::kPayloadSize)
        {
            return false;
        }
        output.Open();
        session.count = (session.size + Packet::kPayloadSize - 1) / Packet::kPayloadSize;
        session.peer = source;
        session.id = packet.session;
        session.active = true;
        std::cout << "START: " << session.size << " байт, window=" << session.window << std::endl;
        return true;
    }

    bool HandlePacket(const Packet& packet, Session& session, ReceivedFile& output)
    {
        if (packet.type == PacketType::Fin)
        {
            return FinishSession(packet, session, output);
        }
        if (session.complete)
        {
            return false;
        }
        if (packet.type == PacketType::Start && packet.sequence == 0
            && packet.payload == std::to_string(session.size) + " " + std::to_string(session.window))
        {
            m_channel.Send(session.peer, {PacketType::StartAck, session.id, 0, {}});
            return true;
        }
        if (packet.type == PacketType::Data)
        {
            return ReceiveData(packet, session, output);
        }
        return false;
    }

    bool ReceiveData(const Packet& packet, Session& session, ReceivedFile& output)
    {
        if (packet.sequence >= session.count)
        {
            return false;
        }
        size_t expected = static_cast<size_t>(
            std::min<uint64_t>(Packet::kPayloadSize, session.size - uint64_t(packet.sequence) * Packet::kPayloadSize));
        if (packet.payload.size() != expected || uint64_t(packet.sequence) >= uint64_t(session.base) + session.window)
        {
            return false;
        }
        if (packet.sequence >= session.base)
        {
            session.buffered.emplace(packet.sequence, packet.payload);
            WriteBufferedData(session, output);
            m_channel.Log("WINDOW base=" + std::to_string(session.base));
        }
        m_channel.Send(session.peer, {PacketType::Ack, session.id, packet.sequence, {}});
        return true;
    }

    void WriteBufferedData(Session& session, ReceivedFile& output)
    {
        while (session.buffered.count(session.base))
        {
            const auto& bytes = session.buffered.at(session.base);
            output.Write(bytes);
            session.written += bytes.size();
            session.buffered.erase(session.base++);
        }
    }

    bool FinishSession(const Packet& packet, Session& session, ReceivedFile& output)
    {
        if (packet.sequence != session.count || !packet.payload.empty() || session.base != session.count
            || session.written != session.size)
        {
            return false;
        }
        if (!session.complete)
        {
            output.Commit();
            session.complete = true;
            std::cout << "Файл сохранён: " << session.written << " байт" << std::endl;
        }
        m_channel.Send(session.peer, {PacketType::FinAck, session.id, packet.sequence, {}});
        return true;
    }

    RdtConfig m_config;
    Net::Socket m_socket;
    Channel m_channel;
};
