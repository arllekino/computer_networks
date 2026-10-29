#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#include <arpa/inet.h>

#include "DnsError.h"
#include "DnsTypes.h"
#include "PacketReader.h"

struct DnsHeader
{
    uint16_t id = 0;
    bool isResponse = false;
    uint8_t opcode = 0;
    bool isAuthoritative = false;
    bool isTruncated = false;
    bool isRecursionDesired = false;
    bool isRecursionAvailable = false;
    bool isAuthenticData = false;
    bool isCheckingDisabled = false;
    int rcode = 0;
};

struct DnsQuestion
{
    std::string name;
    uint16_t type = 0;
    uint16_t dnsClass = 0;
};

struct ResourceRecord
{
    std::string name;
    uint16_t type = 0;
    uint16_t dnsClass = 0;
    uint32_t ttl = 0;
    std::string data;

    std::string ToString() const
    {
        std::ostringstream line;
        line << std::left << std::setw(24) << name << " " << std::setw(7) << ttl << " IN  " << std::setw(7)
             << DnsType::ToString(type) << " " << data;
        return line.str();
    }
};

struct DnsMessage
{
    DnsHeader header;
    std::vector<DnsQuestion> questions;
    std::vector<ResourceRecord> answers;
    std::vector<ResourceRecord> authorities;
    std::vector<ResourceRecord> additionals;
    bool hasEdns = false;
    uint16_t ednsPayloadSize = 0;
    size_t size = 0;

    std::string DescribeFlags() const
    {
        std::string flags;
        auto add = [&flags](bool isSet, const char* name)
        {
            if (isSet)
            {
                flags += (flags.empty() ? "" : " ") + std::string(name);
            }
        };
        add(header.isResponse, "qr");
        add(header.isAuthoritative, "aa");
        add(header.isTruncated, "tc");
        add(header.isRecursionDesired, "rd");
        add(header.isRecursionAvailable, "ra");
        add(header.isAuthenticData, "ad");
        add(header.isCheckingDisabled, "cd");
        return flags;
    }
};

struct QueryOptions
{
    uint16_t ednsPayloadSize = 0;
    bool isDnssecOk = false;
};

class DnsMessageCodec
{
public:
    static std::vector<uint8_t> BuildQuery(uint16_t id, const std::string& name, uint16_t type,
                                           const QueryOptions& options)
    {
        std::vector<uint8_t> packet;
        auto writeU16 = [&packet](uint16_t value)
        {
            packet.push_back(static_cast<uint8_t>(value >> 8));
            packet.push_back(static_cast<uint8_t>(value & 0xFF));
        };

        bool hasEdns = options.ednsPayloadSize > 0;
        writeU16(id);
        writeU16(0x0000);
        writeU16(1);
        writeU16(0);
        writeU16(0);
        writeU16(hasEdns ? 1 : 0);

        WriteName(packet, name);
        writeU16(type);
        writeU16(DnsClass::IN);

        if (hasEdns)
        {
            packet.push_back(0);
            writeU16(DnsType::OPT);
            writeU16(options.ednsPayloadSize);
            writeU16(0);
            writeU16(options.isDnssecOk ? 0x8000 : 0x0000);
            writeU16(0);
        }
        return packet;
    }

    static DnsMessage Parse(const std::vector<uint8_t>& packet)
    {
        if (packet.size() < kHeaderSize)
        {
            throw ParseError("пакет короче заголовка DNS (" + std::to_string(packet.size()) + " байт)");
        }

        PacketReader reader(packet);
        DnsMessage message;
        message.size = packet.size();
        message.header = ParseHeader(reader);
        uint16_t questionCount = reader.ReadU16();
        uint16_t answerCount = reader.ReadU16();
        uint16_t authorityCount = reader.ReadU16();
        uint16_t additionalCount = reader.ReadU16();

        for (uint16_t i = 0; i < questionCount; ++i)
        {
            DnsQuestion question;
            question.name = reader.ReadName();
            question.type = reader.ReadU16();
            question.dnsClass = reader.ReadU16();
            message.questions.push_back(question);
        }

        auto readRecords = [&](uint16_t count, std::vector<ResourceRecord>& section)
        {
            for (uint16_t i = 0; i < count; ++i)
            {
                ResourceRecord record;
                record.name = reader.ReadName();
                record.type = reader.ReadU16();
                record.dnsClass = reader.ReadU16();
                record.ttl = reader.ReadU32();
                uint16_t length = reader.ReadU16();

                if (record.type == DnsType::OPT)
                {
                    message.hasEdns = true;
                    message.ednsPayloadSize = record.dnsClass;
                    message.header.rcode |= static_cast<int>((record.ttl >> 24) & 0xFF) << 4;
                    reader.SetPosition(reader.GetPosition() + length);
                    continue;
                }
                record.data = FormatRdata(reader, record.type, length);
                section.push_back(record);
            }
        };

        try
        {
            readRecords(answerCount, message.answers);
            readRecords(authorityCount, message.authorities);
            readRecords(additionalCount, message.additionals);
        }
        catch (const ParseError&)
        {
            if (!message.header.isTruncated)
            {
                throw;
            }
        }
        return message;
    }

    static std::string NormalizeName(const std::string& name)
    {
        std::string result = name;
        std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c)
        {
            return static_cast<char>(std::tolower(c));
        });
        if (result.empty() || result.back() != '.')
        {
            result += '.';
        }
        return result;
    }

private:
    static void WriteName(std::vector<uint8_t>& packet, const std::string& name)
    {
        if (name == ".")
        {
            packet.push_back(0);
            return;
        }

        size_t start = 0;
        size_t total = 0;
        while (start < name.size())
        {
            size_t dot = name.find('.', start);
            if (dot == std::string::npos)
            {
                dot = name.size();
            }
            size_t length = dot - start;
            if (length == 0 || length > kMaxLabelLength)
            {
                throw ParseError("некорректная метка в имени \"" + name + "\" (длина 1..63)");
            }
            total += length + 1;
            if (total > kMaxNameLength - 1)
            {
                throw ParseError("имя \"" + name + "\" длиннее 255 байт");
            }
            packet.push_back(static_cast<uint8_t>(length));
            packet.insert(packet.end(), name.begin() + static_cast<long>(start), name.begin() + static_cast<long>(dot));
            start = dot + 1;
        }
        packet.push_back(0);
    }

    static constexpr size_t kHeaderSize = 12;
    static constexpr size_t kMaxNameLength = 255;
    static constexpr size_t kMaxLabelLength = 63;

    static std::string ToHex(const std::vector<uint8_t>& bytes)
    {
        std::ostringstream result;
        for (uint8_t byte : bytes)
        {
            result << std::hex << std::uppercase << std::setw(2) << std::setfill('0') << static_cast<int>(byte);
        }
        return result.str();
    }

    static std::string ToBase64(const std::vector<uint8_t>& bytes)
    {
        static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string result;
        for (size_t i = 0; i < bytes.size(); i += 3)
        {
            uint32_t chunk = static_cast<uint32_t>(bytes[i]) << 16;
            if (i + 1 < bytes.size())
            {
                chunk |= static_cast<uint32_t>(bytes[i + 1]) << 8;
            }
            if (i + 2 < bytes.size())
            {
                chunk |= bytes[i + 2];
            }
            result += kAlphabet[(chunk >> 18) & 0x3F];
            result += kAlphabet[(chunk >> 12) & 0x3F];
            result += i + 1 < bytes.size() ? kAlphabet[(chunk >> 6) & 0x3F] : '=';
            result += i + 2 < bytes.size() ? kAlphabet[chunk & 0x3F] : '=';
        }
        return result;
    }

    static std::string FormatTimestamp(uint32_t seconds)
    {
        std::time_t time = static_cast<std::time_t>(seconds);
        std::tm utc{};
        gmtime_r(&time, &utc);
        char buffer[32];
        std::strftime(buffer, sizeof(buffer), "%Y%m%d%H%M%S", &utc);
        return buffer;
    }

    static std::string ReadCharacterStrings(PacketReader& reader, size_t end)
    {
        std::string result;
        while (reader.GetPosition() < end)
        {
            uint8_t length = reader.ReadU8();
            std::vector<uint8_t> bytes = reader.ReadBytes(length);
            result += (result.empty() ? "\"" : " \"");
            for (uint8_t byte : bytes)
            {
                if (byte == '"' || byte == '\\')
                {
                    result += '\\';
                }
                result += std::isprint(byte) ? static_cast<char>(byte) : '?';
            }
            result += '"';
        }
        return result;
    }

    static std::string ReadTypeBitmap(PacketReader& reader, size_t end)
    {
        std::string result;
        while (reader.GetPosition() < end)
        {
            uint8_t window = reader.ReadU8();
            uint8_t length = reader.ReadU8();
            std::vector<uint8_t> bitmap = reader.ReadBytes(length);
            for (size_t i = 0; i < bitmap.size(); ++i)
            {
                for (int bit = 0; bit < 8; ++bit)
                {
                    if (bitmap[i] & (0x80 >> bit))
                    {
                        result += " " + DnsType::ToString(static_cast<uint16_t>(window * 256 + i * 8 + bit));
                    }
                }
            }
        }
        return result;
    }

    static std::string FormatRdata(PacketReader& reader, uint16_t type, size_t length)
    {
        size_t end = reader.GetPosition() + length;
        std::ostringstream data;

        switch (type)
        {
        case DnsType::A:
        case DnsType::AAAA:
        {
            size_t expected = type == DnsType::A ? 4 : 16;
            if (length != expected)
            {
                throw ParseError("неверная длина адреса в " + DnsType::ToString(type));
            }
            std::vector<uint8_t> bytes = reader.ReadBytes(length);
            char text[INET6_ADDRSTRLEN];
            inet_ntop(type == DnsType::A ? AF_INET : AF_INET6, bytes.data(), text, sizeof(text));
            data << text;
            break;
        }
        case DnsType::NS:
        case DnsType::CNAME:
        case DnsType::PTR:
            data << reader.ReadName();
            break;
        case DnsType::MX:
        {
            uint16_t preference = reader.ReadU16();
            data << preference << " " << reader.ReadName();
            break;
        }
        case DnsType::SOA:
        {
            std::string primary = reader.ReadName();
            std::string mailbox = reader.ReadName();
            data << primary << " " << mailbox;
            for (int i = 0; i < 5; ++i)
            {
                data << " " << reader.ReadU32();
            }
            break;
        }
        case DnsType::TXT:
            data << ReadCharacterStrings(reader, end);
            break;
        case DnsType::DS:
        {
            uint16_t keyTag = reader.ReadU16();
            int algorithm = reader.ReadU8();
            int digestType = reader.ReadU8();
            data << keyTag << " " << algorithm << " " << digestType << " "
                 << ToHex(reader.ReadBytes(end - reader.GetPosition()));
            break;
        }
        case DnsType::DNSKEY:
        {
            uint16_t flags = reader.ReadU16();
            int protocol = reader.ReadU8();
            int algorithm = reader.ReadU8();
            data << flags << " " << protocol << " " << algorithm << " "
                 << ToBase64(reader.ReadBytes(end - reader.GetPosition()));
            data << (flags & 0x0001 ? " ; KSK" : " ; ZSK");
            break;
        }
        case DnsType::RRSIG:
        {
            uint16_t typeCovered = reader.ReadU16();
            int algorithm = reader.ReadU8();
            int labels = reader.ReadU8();
            uint32_t originalTtl = reader.ReadU32();
            uint32_t expiration = reader.ReadU32();
            uint32_t inception = reader.ReadU32();
            uint16_t keyTag = reader.ReadU16();
            std::string signer = reader.ReadName();
            data << DnsType::ToString(typeCovered) << " " << algorithm << " " << labels << " " << originalTtl << " "
                 << FormatTimestamp(expiration) << " " << FormatTimestamp(inception) << " " << keyTag << " " << signer
                 << " " << ToBase64(reader.ReadBytes(end - reader.GetPosition()));
            break;
        }
        case DnsType::NSEC:
        {
            std::string next = reader.ReadName();
            data << next << ReadTypeBitmap(reader, end);
            break;
        }
        case DnsType::CAA:
        {
            int flags = reader.ReadU8();
            uint8_t tagLength = reader.ReadU8();
            std::vector<uint8_t> tag = reader.ReadBytes(tagLength);
            std::vector<uint8_t> value = reader.ReadBytes(end - reader.GetPosition());
            data << flags << " " << std::string(tag.begin(), tag.end()) << " \""
                 << std::string(value.begin(), value.end()) << "\"";
            break;
        }
        default:
            data << "\\# " << length << " " << ToHex(reader.ReadBytes(length));
            break;
        }

        if (reader.GetPosition() != end)
        {
            throw ParseError("RDATA записи " + DnsType::ToString(type) + " не совпадает с заявленной длиной");
        }
        return data.str();
    }

    static DnsHeader ParseHeader(PacketReader& reader)
    {
        DnsHeader header;
        header.id = reader.ReadU16();
        uint16_t flags = reader.ReadU16();
        header.isResponse = flags & 0x8000;
        header.opcode = static_cast<uint8_t>((flags >> 11) & 0x0F);
        header.isAuthoritative = flags & 0x0400;
        header.isTruncated = flags & 0x0200;
        header.isRecursionDesired = flags & 0x0100;
        header.isRecursionAvailable = flags & 0x0080;
        header.isAuthenticData = flags & 0x0020;
        header.isCheckingDisabled = flags & 0x0010;
        header.rcode = flags & 0x000F;
        return header;
    }
};
