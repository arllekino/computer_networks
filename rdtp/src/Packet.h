#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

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
    static constexpr std::string_view kMagic = "RDT1";
    static constexpr int kBitsPerByte = 8;
    static constexpr size_t kUint32Size = sizeof(uint32_t);
    static constexpr size_t kTypeOffset = kMagic.size();
    static constexpr size_t kSessionOffset = kTypeOffset + sizeof(uint8_t);
    static constexpr size_t kSequenceOffset = kSessionOffset + kUint32Size;
    static constexpr size_t kLengthOffset = kSequenceOffset + kUint32Size;
    static constexpr size_t kReservedOffset = kLengthOffset + sizeof(uint16_t);
    static constexpr size_t kPayloadOffset = kReservedOffset + kUint32Size;
    static constexpr size_t kChecksumSize = kUint32Size;
    static constexpr size_t kHeaderSize = kPayloadOffset + kChecksumSize;
    static constexpr uint32_t kReservedValue = 0;
    static constexpr uint32_t kCrcInitialValue = 0xffffffff;
    static constexpr uint32_t kCrcPolynomial = 0xedb88320;

    static void Append32(std::string& buffer, uint32_t value)
    {
        for (int shift = (kUint32Size - 1) * kBitsPerByte; shift >= 0; shift -= kBitsPerByte)
        {
            buffer += static_cast<char>(value >> shift);
        }
    }

    static uint32_t Read32(const std::string& buffer, size_t offset)
    {
        uint32_t value = 0;
        for (size_t i = offset; i < offset + kUint32Size; ++i)
        {
            value = (value << kBitsPerByte) | static_cast<unsigned char>(buffer[i]);
        }
        return value;
    }

    static uint32_t Checksum(const std::string& bytes)
    {
        uint32_t crc = kCrcInitialValue;
        for (unsigned char byte : bytes)
        {
            crc ^= byte;
            for (int bit = 0; bit < kBitsPerByte; ++bit)
            {
                crc = (crc >> 1) ^ (kCrcPolynomial & (0u - (crc & 1)));
            }
        }
        return ~crc;
    }

    std::string Encode() const
    {
        std::string bytes(kMagic);
        bytes += static_cast<char>(type);
        Append32(bytes, session);
        Append32(bytes, sequence);
        bytes += static_cast<char>(payload.size() >> kBitsPerByte);
        bytes += static_cast<char>(payload.size());
        Append32(bytes, kReservedValue);
        bytes += payload;
        Append32(bytes, Checksum(bytes));
        return bytes;
    }

    static std::optional<Packet> Decode(const std::string& bytes)
    {
        if (bytes.size() < kHeaderSize || bytes.substr(0, kMagic.size()) != kMagic)
        {
            return std::nullopt;
        }
        auto type = static_cast<unsigned char>(bytes[kTypeOffset]);
        size_t length = (static_cast<unsigned char>(bytes[kLengthOffset]) << kBitsPerByte)
                        | static_cast<unsigned char>(bytes[kLengthOffset + 1]);
        if (type < static_cast<uint8_t>(PacketType::Start) || type > static_cast<uint8_t>(PacketType::FinAck)
            || length > kPayloadSize || bytes.size() != kHeaderSize + length
            || Read32(bytes, kReservedOffset) != kReservedValue
            || Read32(bytes, bytes.size() - kChecksumSize) != Checksum(bytes.substr(0, bytes.size() - kChecksumSize)))
        {
            return std::nullopt;
        }
        return Packet{static_cast<PacketType>(type), Read32(bytes, kSessionOffset), Read32(bytes, kSequenceOffset),
                      bytes.substr(kPayloadOffset, length)};
    }
};
