#pragma once

#include <cstdint>
#include <optional>
#include <string>

enum class PacketType : uint8_t
{
    Start = 1,
    StartAck,
    Data,
    Ack,
    Fin,
    FinAck,
};

struct Packet
{
    PacketType type;
    uint32_t session;
    uint32_t sequence;
    std::string payload;

    static constexpr size_t kPayloadSize = 1024;
    static constexpr size_t kHeaderSize = 23;

    static void Append32(std::string& buffer, uint32_t value)
    {
        for (int shift = 24; shift >= 0; shift -= 8)
        {
            buffer += static_cast<char>(value >> shift);
        }
    }

    static uint32_t Read32(const std::string& buffer, size_t offset)
    {
        uint32_t value = 0;
        for (size_t i = offset; i < offset + 4; ++i)
        {
            value = (value << 8) | static_cast<unsigned char>(buffer[i]);
        }
        return value;
    }

    static uint32_t Checksum(const std::string& bytes)
    {
        uint32_t crc = 0xffffffff;
        for (unsigned char byte : bytes)
        {
            crc ^= byte;
            for (int bit = 0; bit < 8; ++bit)
            {
                crc = (crc >> 1) ^ (0xedb88320 & (0u - (crc & 1)));
            }
        }
        return ~crc;
    }

    std::string Encode() const
    {
        std::string bytes = "RDT1";
        bytes += static_cast<char>(type);
        Append32(bytes, session);
        Append32(bytes, sequence);
        bytes += static_cast<char>(payload.size() >> 8);
        bytes += static_cast<char>(payload.size());
        Append32(bytes, 0); // reserved; must be zero in version 1
        bytes += payload;
        Append32(bytes, Checksum(bytes));
        return bytes;
    }

    static std::optional<Packet> Decode(const std::string& bytes)
    {
        if (bytes.size() < kHeaderSize || bytes.substr(0, 4) != "RDT1")
        {
            return std::nullopt;
        }
        auto type = static_cast<unsigned char>(bytes[4]);
        size_t length = (static_cast<unsigned char>(bytes[13]) << 8) | static_cast<unsigned char>(bytes[14]);
        if (type < 1 || type > 6 || length > kPayloadSize || bytes.size() != kHeaderSize + length
            || Read32(bytes, 15) != 0 || Read32(bytes, bytes.size() - 4) != Checksum(bytes.substr(0, bytes.size() - 4)))
        {
            return std::nullopt;
        }
        return Packet{static_cast<PacketType>(type), Read32(bytes, 5), Read32(bytes, 9), bytes.substr(19, length)};
    }
};
