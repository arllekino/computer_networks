#include <charconv>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include <arpa/inet.h>

#include "DnsCache.h"
#include "DnsClient.h"
#include "DnsError.h"
#include "DnsTypes.h"
#include "IterativeResolver.h"
#include "Trace.h"

namespace
{
const uint16_t kDnssecPayloadSize = 1232;

struct Options
{
    std::string name;
    std::string typeText = "A";
    uint16_t type = DnsType::A;
    bool isDebug = false;
    bool isCacheEnabled = true;
    bool isShowCache = false;
    bool isClearCache = false;
    QueryOptions query;
    bool hasExplicitEdns = false;
};

void PrintUsage(const char* program)
{
    std::cout << "Использование: " << program << " <домен> [тип] [-d] [--edns РАЗМЕР] [--no-cache]\n"
              << "               " << program << " --cache-show | --cache-clear\n"
              << "\n"
              << "  тип            A (по умолчанию), AAAA, NS, CNAME, MX, TXT, SOA, PTR, CAA, DS, DNSKEY, RRSIG,\n"
              << "                 TYPE<N> или DNSSEC (DNSKEY с флагом DO и подписями RRSIG)\n"
              << "  -d             отладка: каждый шаг итеративного разрешения\n"
              << "  --edns РАЗМЕР  добавить EDNS(0) с указанным размером UDP-буфера (по умолчанию EDNS выключен,\n"
              << "                 ответ ограничен 512 байтами, как в RFC 1035)\n"
              << "  --no-cache     не читать и не обновлять кэш\n"
              << "  --cache-show   показать содержимое кэша\n"
              << "  --cache-clear  очистить кэш\n"
              << "\n"
              << "Кэш: " << DnsCache::GetDefaultPath() << " (путь можно задать в $DNS_RESOLVER_CACHE)\n";
}

std::optional<Options> ParseArguments(int argc, char** argv)
{
    Options options;
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i)
    {
        std::string argument = argv[i];
        if (argument == "-h" || argument == "--help")
        {
            PrintUsage(argv[0]);
            std::exit(0);
        }
        if (argument == "-d" || argument == "--debug")
        {
            options.isDebug = true;
        }
        else if (argument == "--no-cache")
        {
            options.isCacheEnabled = false;
        }
        else if (argument == "--cache-show")
        {
            options.isShowCache = true;
        }
        else if (argument == "--cache-clear")
        {
            options.isClearCache = true;
        }
        else if (argument == "--edns" && i + 1 < argc)
        {
            std::string value = argv[++i];
            int size = 0;
            auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), size);
            if (error != std::errc() || end != value.data() + value.size() || size < 512 || size > 65535)
            {
                std::cerr << "Ошибка: размер EDNS-буфера должен быть 512..65535\n";
                return std::nullopt;
            }
            options.query.ednsPayloadSize = static_cast<uint16_t>(size);
            options.hasExplicitEdns = true;
        }
        else if (!argument.empty() && argument[0] == '-')
        {
            std::cerr << "Ошибка: неизвестный флаг " << argument << "\n";
            return std::nullopt;
        }
        else
        {
            positional.push_back(argument);
        }
    }

    if (options.isShowCache || options.isClearCache)
    {
        if (!positional.empty())
        {
            return std::nullopt;
        }
        return options;
    }
    if (positional.empty() || positional.size() > 2)
    {
        return std::nullopt;
    }

    options.name = positional[0];
    if (positional.size() == 2)
    {
        options.typeText = positional[1];
    }

    if (options.typeText == "DNSSEC" || options.typeText == "dnssec")
    {
        options.type = DnsType::DNSKEY;
        options.query.isDnssecOk = true;
        if (!options.hasExplicitEdns)
        {
            options.query.ednsPayloadSize = kDnssecPayloadSize;
        }
    }
    else if (!DnsType::FromString(options.typeText, options.type))
    {
        std::cerr << "Ошибка: неизвестный тип записи " << options.typeText << "\n";
        return std::nullopt;
    }
    return options;
}

std::string PrepareName(const std::string& name, uint16_t type)
{
    in_addr address{};
    if (type == DnsType::PTR && inet_pton(AF_INET, name.c_str(), &address) == 1)
    {
        const auto* bytes = reinterpret_cast<const unsigned char*>(&address);
        return std::to_string(bytes[3]) + "." + std::to_string(bytes[2]) + "." + std::to_string(bytes[1]) + "."
            + std::to_string(bytes[0]) + ".in-addr.arpa.";
    }
    return name;
}

int PrintResult(const ResolveResult& result, const Options& options, const std::string& name)
{
    switch (result.status)
    {
    case ResolveResult::Status::Success:
        for (const ResourceRecord& record : result.answers)
        {
            std::cout << record.ToString() << "\n";
        }
        return 0;
    case ResolveResult::Status::NxDomain:
        std::cerr << "Домен " << name << " не существует (NXDOMAIN)\n";
        return 1;
    case ResolveResult::Status::NoData:
        for (const ResourceRecord& record : result.answers)
        {
            std::cout << record.ToString() << "\n";
        }
        std::cerr << "У " << name << " нет записей типа " << options.typeText << " (NODATA)\n";
        return 1;
    case ResolveResult::Status::Failure:
        std::cerr << "Не удалось разрешить " << name << ": " << result.error << "\n";
        return 2;
    }
    return 2;
}
}

int main(int argc, char** argv)
{
    std::optional<Options> parsed = ParseArguments(argc, argv);
    if (!parsed)
    {
        PrintUsage(argv[0]);
        return 1;
    }
    const Options& options = *parsed;

    DnsCache cache(DnsCache::GetDefaultPath());
    if (options.isShowCache || options.isClearCache)
    {
        cache.Load();
        if (options.isClearCache)
        {
            cache.Clear();
            std::cout << "Кэш очищен: " << cache.GetPath() << "\n";
        }
        if (options.isShowCache)
        {
            cache.Print(std::cout);
        }
        return 0;
    }

    std::string name;
    try
    {
        name = DnsMessageCodec::NormalizeName(PrepareName(options.name, options.type));
        DnsMessageCodec::BuildQuery(0, name, options.type, options.query);
    }
    catch (const ParseError& error)
    {
        std::cerr << "Ошибка: " << error.what() << "\n";
        return 2;
    }

    if (options.isCacheEnabled)
    {
        cache.Load();
    }

    Trace trace(options.isDebug);
    DnsClient client(options.query, trace);
    IterativeResolver resolver(client, options.isCacheEnabled ? &cache : nullptr, trace);

    trace.Log("Запрос: " + name + " " + DnsType::ToString(options.type) + (options.query.isDnssecOk ? " +DO" : "")
              + ", RD=0");
    auto start = std::chrono::steady_clock::now();
    ResolveResult result = resolver.Resolve(name, options.type);
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);

    if (options.isCacheEnabled)
    {
        cache.Save();
    }

    const DnsClient::Statistics& statistics = client.GetStatistics();
    trace.Log("");
    trace.Log("Время: " + std::to_string(elapsed.count()) + " мс, UDP: " + std::to_string(statistics.udpQueries)
              + ", TCP: " + std::to_string(statistics.tcpQueries)
              + ", TC: " + std::to_string(statistics.truncatedResponses) + ", ошибок: "
              + std::to_string(statistics.failures) + (result.isFromCache ? ", из кэша" : ""));
    if (options.isDebug)
    {
        std::cerr << "\n";
    }
    return PrintResult(result, options, name);
}
