#pragma once

#include <algorithm>
#include <cstdint>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "DnsCache.h"
#include "DnsClient.h"
#include "DnsMessage.h"
#include "DnsTypes.h"
#include "Trace.h"

struct ResolveResult
{
    enum class Status
    {
        Success,
        NxDomain,
        NoData,
        Failure,
    };

    Status status = Status::Failure;
    std::vector<ResourceRecord> answers;
    std::vector<ResourceRecord> authority;
    std::string error;
    bool isFromCache = false;
};

class IterativeResolver
{
public:
    IterativeResolver(DnsClient& client, DnsCache* cache, Trace& trace)
        : m_client(client)
        , m_cache(cache)
        , m_trace(trace)
        , m_queryBudget(kMaxQueries)
        , m_stepCount(0)
    {}

    ResolveResult Resolve(const std::string& name, uint16_t type)
    {
        m_queryBudget = kMaxQueries;
        m_stepCount = 0;
        return ResolveName(DnsMessageCodec::NormalizeName(name), type, 0);
    }

private:
    ResolveResult ResolveName(const std::string& name, uint16_t type, int depth)
    {
        ResolveResult result;
        if (depth > kMaxDepth)
        {
            result.error = "слишком глубокая цепочка зависимостей при разрешении " + name;
            return result;
        }

        if (m_cache != nullptr)
        {
            std::vector<ResourceRecord> cached = m_cache->Lookup(name, type);
            if (!cached.empty())
            {
                m_trace.Log("Кэш: " + name + " " + DnsType::ToString(type) + ", TTL "
                            + std::to_string(cached.front().ttl));
                result.status = ResolveResult::Status::Success;
                result.answers = cached;
                result.isFromCache = true;
                return result;
            }
            std::vector<ResourceRecord> alias = m_cache->Lookup(name, DnsType::CNAME);
            if (type != DnsType::CNAME && !alias.empty())
            {
                m_trace.Log("Кэш: " + name + " CNAME " + alias.front().data);
                return FollowCname(name, type, {alias.front()}, alias.front().data, depth);
            }
        }

        std::string zone;
        std::vector<NameServer> servers = FindCachedServers(name, zone);
        if (servers.empty())
        {
            zone = ".";
            servers = GetRootServers();
            m_trace.Log("Начинаем с корня, серверов: " + std::to_string(servers.size()));
        }
        else
        {
            m_trace.Log("Кэш: серверы зоны " + zone);
        }
        return QueryServers(name, type, zone, servers, depth);
    }

    ResolveResult QueryServers(
        const std::string& name,
        uint16_t type,
        std::string zone,
        std::vector<NameServer> servers,
        int depth)
    {
        ResolveResult result;
        size_t index = 0;
        while (index < servers.size())
        {
            NameServer server = servers[index++];
            if (server.ip.empty())
            {
                std::vector<NameServer> resolved = ResolveServerAddresses(server, depth);
                servers.insert(servers.begin() + static_cast<long>(index), resolved.begin(), resolved.end());
                continue;
            }
            if (--m_queryBudget < 0)
            {
                result.error = "исчерпан лимит запросов (" + std::to_string(kMaxQueries)
                    + ") - похоже на петлю делегирования";
                return result;
            }

            m_trace.Log("");
            m_trace.Log("Шаг " + std::to_string(++m_stepCount) + ": " + server.name + " (" + server.ip + "), зона "
                        + zone);

            DnsMessage response;
            try
            {
                response = m_client.Query(server, name, type);
            }
            catch (const std::exception& error)
            {
                m_trace.Log("Ошибка: " + std::string(error.what()) + ", следующий сервер");
                result.error = error.what();
                continue;
            }

            int rcode = response.header.rcode;
            if (rcode == DnsRcode::NxDomain)
            {
                m_trace.Log("NXDOMAIN: " + name);
                result.status = ResolveResult::Status::NxDomain;
                for (const ResourceRecord& record : response.authorities)
                {
                    if (record.type == DnsType::SOA)
                    {
                        result.authority.push_back(record);
                    }
                }
                return result;
            }
            if (rcode != DnsRcode::NoError)
            {
                m_trace.Log(DnsRcode::ToString(rcode) + ", следующий сервер");
                result.error = "сервер " + server.name + " ответил " + DnsRcode::ToString(rcode);
                continue;
            }

            std::vector<ResourceRecord> matching;
            const ResourceRecord* alias = nullptr;
            bool hasRequestedType = false;
            for (const ResourceRecord& record : response.answers)
            {
                if (record.name != name)
                {
                    continue;
                }
                if (record.type == type || record.type == DnsType::RRSIG)
                {
                    matching.push_back(record);
                    hasRequestedType = hasRequestedType || record.type == type;
                }
                else if (record.type == DnsType::CNAME && alias == nullptr)
                {
                    alias = &record;
                }
            }

            if (hasRequestedType)
            {
                m_trace.Log("Ответ: записей " + std::to_string(matching.size())
                            + (response.header.isAuthoritative ? ", aa" : ""));
                StoreInCache(matching);
                result.status = ResolveResult::Status::Success;
                result.answers = matching;
                return result;
            }
            if (alias != nullptr && type != DnsType::CNAME)
            {
                m_trace.Log("CNAME: " + name + " -> " + alias->data);
                StoreInCache({*alias});
                return FollowCname(name, type, {*alias}, alias->data, depth);
            }

            std::string childZone;
            std::vector<NameServer> next;
            if (FindReferral(response, name, zone, childZone, next))
            {
                auto hasGlue = [](const NameServer& entry)
                {
                    return !entry.ip.empty();
                };
                size_t withGlue = static_cast<size_t>(std::count_if(next.begin(), next.end(), hasGlue));
                m_trace.Log("Реферал на зону " + childZone + ", NS: " + std::to_string(next.size()) + ", glue: "
                            + std::to_string(withGlue));
                zone = childZone;
                servers = next;
                index = 0;
                continue;
            }

            bool hasSoa = std::any_of(response.authorities.begin(), response.authorities.end(),
                                      [](const ResourceRecord& record)
            {
                return record.type == DnsType::SOA;
            });
            if (response.header.isAuthoritative || hasSoa)
            {
                m_trace.Log("NODATA: " + name + " " + DnsType::ToString(type));
                result.status = ResolveResult::Status::NoData;
                for (const ResourceRecord& record : response.authorities)
                {
                    if (record.type == DnsType::SOA)
                    {
                        result.authority.push_back(record);
                    }
                }
                return result;
            }

            m_trace.Log("Lame delegation, следующий сервер");
            result.error = "сервер " + server.name + " не обслуживает зону " + zone;
        }

        if (result.error.empty())
        {
            result.error = "ни один сервер зоны " + zone + " не ответил";
        }
        return result;
    }

    std::vector<NameServer> ResolveServerAddresses(const NameServer& server, int depth)
    {
        m_trace.Log("Нет glue для " + server.name + ", разрешаем отдельно");
        std::vector<NameServer> resolved;
        {
            TraceIndent indent(m_trace);
            ResolveResult addresses = ResolveName(server.name, DnsType::A, depth + 1);
            for (const ResourceRecord& record : addresses.answers)
            {
                if (record.type == DnsType::A)
                {
                    resolved.push_back({server.name, record.data});
                }
            }
        }
        m_trace.Log(resolved.empty() ? "Не удалось разрешить " + server.name
                                     : server.name + " = " + resolved.front().ip);
        return resolved;
    }

    ResolveResult FollowCname(const std::string& name, uint16_t type, const std::vector<ResourceRecord>& chain,
                              const std::string& target, int depth)
    {
        if (target == name)
        {
            ResolveResult result;
            result.error = "CNAME указывает сам на себя: " + name;
            return result;
        }

        ResolveResult result;
        {
            TraceIndent indent(m_trace);
            result = ResolveName(target, type, depth + 1);
        }
        result.answers.insert(result.answers.begin(), chain.begin(), chain.end());
        return result;
    }

    bool FindReferral(const DnsMessage& response, const std::string& name, const std::string& zone,
                      std::string& childZone, std::vector<NameServer>& servers)
    {
        std::vector<ResourceRecord> nameServers;
        for (const ResourceRecord& record : response.authorities)
        {
            if (record.type == DnsType::NS && record.name != zone && IsSubdomain(record.name, zone)
                && IsSubdomain(name, record.name))
            {
                if (!nameServers.empty() && nameServers.front().name != record.name)
                {
                    continue;
                }
                nameServers.push_back(record);
            }
        }
        if (nameServers.empty())
        {
            return false;
        }
        childZone = nameServers.front().name;

        std::set<std::string> nsNames;
        for (const ResourceRecord& record : nameServers)
        {
            nsNames.insert(record.data);
        }

        std::vector<ResourceRecord> glue;
        for (const ResourceRecord& record : response.additionals)
        {
            if (record.type == DnsType::A && nsNames.count(record.name) && IsSubdomain(record.name, zone))
            {
                glue.push_back(record);
            }
        }

        std::vector<NameServer> withAddress;
        std::vector<NameServer> withoutAddress;
        for (const std::string& nsName : nsNames)
        {
            bool hasGlue = false;
            for (const ResourceRecord& record : glue)
            {
                if (record.name == nsName)
                {
                    withAddress.push_back({nsName, record.data});
                    hasGlue = true;
                }
            }
            if (!hasGlue && !IsSubdomain(nsName, childZone))
            {
                withoutAddress.push_back({nsName, ""});
            }
        }

        std::shuffle(withAddress.begin(), withAddress.end(), std::mt19937(std::random_device{}()));
        servers = withAddress;
        servers.insert(servers.end(), withoutAddress.begin(), withoutAddress.end());

        StoreInCache(nameServers);
        StoreInCache(glue);
        return !servers.empty();
    }

    std::vector<NameServer> FindCachedServers(const std::string& name, std::string& zone)
    {
        if (m_cache == nullptr)
        {
            return {};
        }

        for (std::string candidate = name; candidate != "."; candidate = GetParent(candidate))
        {
            std::vector<NameServer> servers;
            for (const ResourceRecord& ns : m_cache->Lookup(candidate, DnsType::NS))
            {
                for (const ResourceRecord& address : m_cache->Lookup(ns.data, DnsType::A))
                {
                    servers.push_back({ns.data, address.data});
                }
            }
            if (!servers.empty())
            {
                zone = candidate;
                std::shuffle(servers.begin(), servers.end(), std::mt19937(std::random_device{}()));
                return servers;
            }
        }
        return {};
    }

    void StoreInCache(const std::vector<ResourceRecord>& records)
    {
        if (m_cache != nullptr)
        {
            m_cache->Store(records);
        }
    }

    static std::vector<NameServer> GetRootServers()
    {
        std::vector<NameServer> servers = {
            {"a.root-servers.net.", "198.41.0.4"},
            {"b.root-servers.net.", "170.247.170.2"},
            {"c.root-servers.net.", "192.33.4.12"},
            {"d.root-servers.net.", "199.7.91.13"},
            {"e.root-servers.net.", "192.203.230.10"},
            {"f.root-servers.net.", "192.5.5.241"},
            {"g.root-servers.net.", "192.112.36.4"},
            {"h.root-servers.net.", "198.97.190.53"},
            {"i.root-servers.net.", "192.36.148.17"},
            {"j.root-servers.net.", "192.58.128.30"},
            {"k.root-servers.net.", "193.0.14.129"},
            {"l.root-servers.net.", "199.7.83.42"},
            {"m.root-servers.net.", "202.12.27.33"},
        };
        std::shuffle(servers.begin(), servers.end(), std::mt19937(std::random_device{}()));
        return servers;
    }

    static bool IsSubdomain(const std::string& name, const std::string& zone)
    {
        if (zone == "." || name == zone)
        {
            return true;
        }
        return name.size() > zone.size() && name.compare(name.size() - zone.size(), zone.size(), zone) == 0
            && name[name.size() - zone.size() - 1] == '.';
    }

    static std::string GetParent(const std::string& name)
    {
        size_t dot = name.find('.');
        if (dot == std::string::npos || dot + 1 >= name.size())
        {
            return ".";
        }
        return name.substr(dot + 1);
    }

    DnsClient& m_client;
    DnsCache* m_cache;
    Trace& m_trace;
    int m_queryBudget;
    int m_stepCount;

    static constexpr int kMaxDepth = 12;
    static constexpr int kMaxQueries = 80;

};
