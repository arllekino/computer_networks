#pragma once

#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

#include "DnsError.h"

class PacketReader
{
public:
    explicit PacketReader(const std::vector<uint8_t>& packet)
        : m_packet(packet)
        , m_position(0)
    {}

    uint8_t ReadU8()
    {
        Require(1);
        return m_packet[m_position++];
    }

    uint16_t ReadU16()
    {
        Require(2);
        uint16_t value = static_cast<uint16_t>((m_packet[m_position] << 8) | m_packet[m_position + 1]);
        m_position += 2;
        return value;
    }

    uint32_t ReadU32()
    {
        uint32_t high = ReadU16();
        return (high << 16) | ReadU16();
    }

    std::vector<uint8_t> ReadBytes(size_t count)
    {
        Require(count);
        std::vector<uint8_t> bytes(m_packet.begin() + static_cast<long>(m_position),
                                   m_packet.begin() + static_cast<long>(m_position + count));
        m_position += count;
        return bytes;
    }

    std::string ReadName()
    {
        std::string name;
        size_t position = m_position;
        size_t resumePosition = 0;
        bool hasJumped = false;
        int jumps = 0;

        while (true)
        {
            if (position >= m_packet.size())
            {
                throw ParseError("имя выходит за границу пакета");
            }
            uint8_t length = m_packet[position];

            if ((length & 0xC0) == 0xC0)
            {
                if (position + 1 >= m_packet.size())
                {
                    throw ParseError("обрезанный указатель сжатия");
                }
                size_t target = static_cast<size_t>(((length & 0x3F) << 8) | m_packet[position + 1]);
                if (target >= position || ++jumps > kMaxCompressionJumps)
                {
                    throw ParseError("указатель сжатия ведёт вперёд или зацикливается");
                }
                if (!hasJumped)
                {
                    resumePosition = position + 2;
                    hasJumped = true;
                }
                position = target;
                continue;
            }
            if ((length & 0xC0) != 0)
            {
                throw ParseError("неподдерживаемый тип метки");
            }

            ++position;
            if (length == 0)
            {
                break;
            }
            if (position + length > m_packet.size())
            {
                throw ParseError("метка выходит за границу пакета");
            }
            for (size_t i = 0; i < length; ++i)
            {
                char c = static_cast<char>(std::tolower(m_packet[position + i]));
                if (c == '.' || c == '\\')
                {
                    name += '\\';
                    name += c;
                }
                else if (std::isprint(static_cast<unsigned char>(c)))
                {
                    name += c;
                }
                else
                {
                    char escaped[8];
                    std::snprintf(escaped, sizeof(escaped), "\\%03u", static_cast<unsigned char>(c));
                    name += escaped;
                }
            }
            name += '.';
            position += length;
            if (name.size() > kMaxNameLength * 4)
            {
                throw ParseError("слишком длинное имя");
            }
        }

        m_position = hasJumped ? resumePosition : position;
        return name.empty() ? "." : name;
    }

    size_t GetPosition() const
    {
        return m_position;
    }

    void SetPosition(size_t position)
    {
        if (position > m_packet.size())
        {
            throw ParseError("выход за границу пакета");
        }
        m_position = position;
    }

private:
    static constexpr size_t kMaxNameLength = 255;
    static constexpr int kMaxCompressionJumps = 64;

    void Require(size_t count) const
    {
        if (m_position + count > m_packet.size())
        {
            throw ParseError("пакет обрезан: нужно ещё " + std::to_string(count) + " байт на смещении "
                             + std::to_string(m_position));
        }
    }

    const std::vector<uint8_t>& m_packet;
    size_t m_position;
};
