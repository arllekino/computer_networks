#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <string>

struct DnsType
{
    static constexpr uint16_t A = 1;
    static constexpr uint16_t NS = 2;
    static constexpr uint16_t CNAME = 5;
    static constexpr uint16_t SOA = 6;
    static constexpr uint16_t PTR = 12;
    static constexpr uint16_t MX = 15;
    static constexpr uint16_t TXT = 16;
    static constexpr uint16_t AAAA = 28;
    static constexpr uint16_t OPT = 41;
    static constexpr uint16_t DS = 43;
    static constexpr uint16_t RRSIG = 46;
    static constexpr uint16_t NSEC = 47;
    static constexpr uint16_t DNSKEY = 48;
    static constexpr uint16_t CAA = 257;

    static std::string ToString(uint16_t type)
    {
        auto found = GetTypeNames().find(type);
        return found != GetTypeNames().end() ? found->second : "TYPE" + std::to_string(type);
    }

    static bool FromString(const std::string& text, uint16_t& type)
    {
        std::string upper = text;
        std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c)
        {
            return static_cast<char>(std::toupper(c));
        });

        for (const auto& entry : GetTypeNames())
        {
            if (entry.second == upper && entry.first != OPT)
            {
                type = entry.first;
                return true;
            }
        }

        if (upper.size() > 4 && upper.compare(0, 4, "TYPE") == 0)
        {
            char* end = nullptr;
            long number = std::strtol(upper.c_str() + 4, &end, 10);
            if (*end == '\0' && number > 0 && number <= 65535)
            {
                type = static_cast<uint16_t>(number);
                return true;
            }
        }
        return false;
    }

private:
    static const std::map<uint16_t, std::string>& GetTypeNames()
    {
        static const std::map<uint16_t, std::string> kNames = {
            {DnsType::A, "A"},
            {DnsType::NS, "NS"},
            {DnsType::CNAME, "CNAME"},
            {DnsType::SOA, "SOA"},
            {DnsType::PTR, "PTR"},
            {DnsType::MX, "MX"},
            {DnsType::TXT, "TXT"},
            {DnsType::AAAA, "AAAA"},
            {DnsType::OPT, "OPT"},
            {DnsType::DS, "DS"},
            {DnsType::RRSIG, "RRSIG"},
            {DnsType::NSEC, "NSEC"},
            {DnsType::DNSKEY, "DNSKEY"},
            {DnsType::CAA, "CAA"},
        };
        return kNames;
    }
};

struct DnsRcode
{
    static constexpr int NoError = 0;
    static constexpr int FormErr = 1;
    static constexpr int ServFail = 2;
    static constexpr int NxDomain = 3;
    static constexpr int NotImp = 4;
    static constexpr int Refused = 5;

    static std::string ToString(int rcode)
    {
        switch (rcode)
        {
        case NoError:
            return "NOERROR";
        case FormErr:
            return "FORMERR";
        case ServFail:
            return "SERVFAIL";
        case NxDomain:
            return "NXDOMAIN";
        case NotImp:
            return "NOTIMP";
        case Refused:
            return "REFUSED";
        default:
            return "RCODE" + std::to_string(rcode);
        }
    }
};

struct DnsClass
{
    static constexpr uint16_t IN = 1;
};
