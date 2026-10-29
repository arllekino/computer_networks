#pragma once

#include <chrono>
#include <cstdint>
#include <random>
#include <string>

#include "DnsError.h"
#include "DnsMessage.h"
#include "DnsTypes.h"
#include "TcpTransport.h"
#include "Trace.h"
#include "UdpTransport.h"

struct NameServer
{
    std::string name;
    std::string ip;
};

class DnsClient
{
public:
    struct Statistics
    {
        int udpQueries = 0;
        int tcpQueries = 0;
        int truncatedResponses = 0;
        int failures = 0;
    };

    DnsClient(const QueryOptions& options, Trace& trace)
        : m_options(options)
        , m_trace(trace)
        , m_udp(kUdpTimeout)
        , m_tcp(kTcpTimeout)
        , m_random(std::random_device{}())
    {}

    DnsMessage Query(const NameServer& server, const std::string& name, uint16_t type)
    {
        QueryOptions options = m_options;
        DnsMessage response = QueryUdp(server, name, type, options);

        if (response.header.rcode == DnsRcode::FormErr && options.ednsPayloadSize > 0)
        {
            m_trace.Log("FORMERR на запрос с EDNS, повтор без OPT");
            options = QueryOptions();
            response = QueryUdp(server, name, type, options);
        }

        if (!response.header.isTruncated)
        {
            return response;
        }

        ++m_statistics.truncatedResponses;
        std::string limit = options.ednsPayloadSize > 0 ? std::to_string(options.ednsPayloadSize) : "512";
        m_trace.Log("TC=1 (лимит " + limit + " байт, получено " + std::to_string(response.size) + "), повтор по TCP");
        try
        {
            return QueryTcp(server, name, type, options);
        }
        catch (const TransportError& error)
        {
            ++m_statistics.failures;
            if (!response.answers.empty())
            {
                m_trace.Log("TCP: " + std::string(error.what()) + ", используем UDP-ответ ("
                            + std::to_string(response.answers.size()) + " записей)");
                return response;
            }
            throw;
        }
    }

    const Statistics& GetStatistics() const
    {
        return m_statistics;
    }

private:
    DnsMessage QueryUdp(const NameServer& server, const std::string& name, uint16_t type, const QueryOptions& options)
    {
        uint16_t id = GenerateId();
        std::vector<uint8_t> query = DnsMessageCodec::BuildQuery(id, name, type, options);
        m_trace.Log("-> UDP " + server.ip + " (" + server.name + "): " + name + " " + DnsType::ToString(type) + ", id "
                    + std::to_string(id) + ", " + std::to_string(query.size()) + " байт"
                    + (options.ednsPayloadSize > 0 ? ", EDNS " + std::to_string(options.ednsPayloadSize) : "")
                    + (options.isDnssecOk ? " +DO" : ""));

        ++m_statistics.udpQueries;
        auto start = std::chrono::steady_clock::now();
        try
        {
            DnsMessage response = DnsMessageCodec::Parse(m_udp.Exchange(server.ip, query, id));
            Validate(response, id, name, type);
            DescribeResponse(response, "UDP", MillisecondsSince(start));
            return response;
        }
        catch (const std::exception&)
        {
            ++m_statistics.failures;
            throw;
        }
    }

    DnsMessage QueryTcp(const NameServer& server, const std::string& name, uint16_t type, const QueryOptions& options)
    {
        uint16_t id = GenerateId();
        std::vector<uint8_t> query = DnsMessageCodec::BuildQuery(id, name, type, options);
        m_trace.Log("-> TCP " + server.ip + ":53: " + name + " " + DnsType::ToString(type) + ", id "
                    + std::to_string(id) + ", " + std::to_string(query.size()) + " байт + 2 байта длины");

        ++m_statistics.tcpQueries;
        auto start = std::chrono::steady_clock::now();
        DnsMessage response = DnsMessageCodec::Parse(m_tcp.Exchange(server.ip, query));
        Validate(response, id, name, type);
        DescribeResponse(response, "TCP", MillisecondsSince(start));
        return response;
    }

    void Validate(const DnsMessage& response, uint16_t id, const std::string& name, uint16_t type) const
    {
        if (!response.header.isResponse || response.header.id != id)
        {
            throw ParseError("пришёл не ответ на наш запрос (QR/ID не совпадают)");
        }
        if (response.header.rcode != DnsRcode::FormErr
            && (response.questions.size() != 1 || response.questions[0].name != name
                || response.questions[0].type != type))
        {
            throw ParseError("секция вопроса в ответе не совпадает с запросом");
        }
    }

    uint16_t GenerateId()
    {
        return static_cast<uint16_t>(std::uniform_int_distribution<int>(0, 65535)(m_random));
    }

    void DescribeResponse(const DnsMessage& response, const char* transport, long long milliseconds) const
    {
        m_trace.Log("<- " + std::string(transport) + ": " + std::to_string(response.size) + " байт за "
                    + std::to_string(milliseconds) + " мс, " + DnsRcode::ToString(response.header.rcode) + ", флаги ["
                    + response.DescribeFlags() + "], ответов " + std::to_string(response.answers.size())
                    + ", полномочий " + std::to_string(response.authorities.size()) + ", дополнительных "
                    + std::to_string(response.additionals.size()));
    }

    QueryOptions m_options;
    Trace& m_trace;
    UdpTransport m_udp;
    TcpTransport m_tcp;
    std::mt19937 m_random;
    Statistics m_statistics;

    static constexpr auto kUdpTimeout = std::chrono::milliseconds(2000);
    static constexpr auto kTcpTimeout = std::chrono::milliseconds(4000);

    static long long MillisecondsSince(std::chrono::steady_clock::time_point start)
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    }
};
