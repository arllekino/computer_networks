#pragma once

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <ostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "DnsMessage.h"
#include "DnsTypes.h"

class DnsCache
{
public:
    explicit DnsCache(std::string path)
        : m_path(std::move(path))
        , m_isDirty(false)
    {}

    void Load()
    {
        std::ifstream file(m_path);
        std::string line;
        while (std::getline(file, line))
        {
            if (line.empty() || line[0] == '#')
            {
                continue;
            }

            std::istringstream fields(line);
            std::string expiresAt;
            std::string name;
            std::string type;
            std::string ttl;
            std::string data;
            if (!std::getline(fields, expiresAt, '\t') || !std::getline(fields, name, '\t')
                || !std::getline(fields, type, '\t') || !std::getline(fields, ttl, '\t') || !std::getline(fields, data))
            {
                continue;
            }

            Entry entry;
            entry.expiresAt = static_cast<std::time_t>(std::strtoll(expiresAt.c_str(), nullptr, 10));
            entry.record.name = name;
            entry.record.type = static_cast<uint16_t>(std::strtoul(type.c_str(), nullptr, 10));
            entry.record.dnsClass = DnsClass::IN;
            entry.record.ttl = static_cast<uint32_t>(std::strtoul(ttl.c_str(), nullptr, 10));
            entry.record.data = Unescape(data);
            m_entries[{entry.record.name, entry.record.type}].push_back(entry);
        }
        RemoveExpired();
    }

    void Save()
    {
        RemoveExpired();
        if (!m_isDirty)
        {
            return;
        }

        std::string temporaryPath = m_path + ".tmp";
        {
            std::ofstream file(temporaryPath, std::ios::trunc);
            if (!file)
            {
                std::cerr << "Не удалось сохранить кэш в " << m_path << ": " << std::strerror(errno) << "\n";
                return;
            }
            file << kFileHeader << "\n";
            for (const auto& entry : m_entries)
            {
                for (const Entry& cached : entry.second)
                {
                    file << cached.expiresAt << "\t" << cached.record.name << "\t" << cached.record.type << "\t"
                         << cached.record.ttl << "\t" << Escape(cached.record.data) << "\n";
                }
            }
        }
        if (std::rename(temporaryPath.c_str(), m_path.c_str()) != 0)
        {
            std::cerr << "Не удалось сохранить кэш в " << m_path << ": " << std::strerror(errno) << "\n";
            std::remove(temporaryPath.c_str());
            return;
        }
        m_isDirty = false;
    }

    std::vector<ResourceRecord> Lookup(const std::string& name, uint16_t type)
    {
        std::vector<ResourceRecord> result;
        auto found = m_entries.find({name, type});
        if (found == m_entries.end())
        {
            return result;
        }

        std::time_t now = std::time(nullptr);
        for (const Entry& entry : found->second)
        {
            if (entry.expiresAt > now)
            {
                ResourceRecord record = entry.record;
                record.ttl = static_cast<uint32_t>(entry.expiresAt - now);
                result.push_back(record);
            }
        }
        return result;
    }

    void Store(const std::vector<ResourceRecord>& records)
    {
        std::map<Key, std::vector<Entry>> incoming;
        std::time_t now = std::time(nullptr);
        for (const ResourceRecord& record : records)
        {
            if (record.ttl == 0 || record.dnsClass != DnsClass::IN)
            {
                continue;
            }
            std::vector<Entry>& entries = incoming[{record.name, record.type}];
            bool isDuplicate = false;
            for (const Entry& entry : entries)
            {
                isDuplicate = isDuplicate || entry.record.data == record.data;
            }
            if (!isDuplicate)
            {
                entries.push_back({record, now + static_cast<std::time_t>(record.ttl)});
            }
        }

        for (auto& entry : incoming)
        {
            m_entries[entry.first] = std::move(entry.second);
            m_isDirty = true;
        }
    }

    void Clear()
    {
        m_entries.clear();
        m_isDirty = true;
        Save();
    }

    void Print(std::ostream& stream)
    {
        RemoveExpired();
        std::time_t now = std::time(nullptr);
        size_t count = 0;
        for (const auto& entry : m_entries)
        {
            for (const Entry& cached : entry.second)
            {
                ResourceRecord record = cached.record;
                record.ttl = static_cast<uint32_t>(cached.expiresAt - now);
                stream << record.ToString() << "\n";
                ++count;
            }
        }
        stream << ";; записей в кэше: " << count << " (" << m_path << ")\n";
    }

    const std::string& GetPath() const
    {
        return m_path;
    }

    static std::string GetDefaultPath()
    {
        if (const char* path = std::getenv("DNS_RESOLVER_CACHE"))
        {
            return path;
        }
        const char* home = std::getenv("HOME");
        return std::string(home != nullptr ? home : ".") + "/.dns_resolver_cache";
    }

private:
    struct Entry
    {
        ResourceRecord record;
        std::time_t expiresAt;
    };
    using Key = std::pair<std::string, uint16_t>;

    void RemoveExpired()
    {
        std::time_t now = std::time(nullptr);
        for (auto entry = m_entries.begin(); entry != m_entries.end();)
        {
            std::vector<Entry>& entries = entry->second;
            size_t before = entries.size();
            for (auto cached = entries.begin(); cached != entries.end();)
            {
                cached = cached->expiresAt <= now ? entries.erase(cached) : cached + 1;
            }
            m_isDirty = m_isDirty || entries.size() != before;
            entry = entries.empty() ? m_entries.erase(entry) : std::next(entry);
        }
    }

    static std::string Escape(const std::string& text)
    {
        std::string result;
        for (char c : text)
        {
            if (c == '\\')
            {
                result += "\\\\";
            }
            else if (c == '\t')
            {
                result += "\\t";
            }
            else if (c == '\n')
            {
                result += "\\n";
            }
            else
            {
                result += c;
            }
        }
        return result;
    }

    static std::string Unescape(const std::string& text)
    {
        std::string result;
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] != '\\' || i + 1 == text.size())
            {
                result += text[i];
                continue;
            }
            char next = text[++i];
            result += next == 't' ? '\t' : next == 'n' ? '\n' : next;
        }
        return result;
    }

    std::string m_path;
    std::map<Key, std::vector<Entry>> m_entries;
    bool m_isDirty;

    static constexpr const char* kFileHeader = "# dns_resolver cache: expires_at\tname\ttype\tttl\tdata";
};
