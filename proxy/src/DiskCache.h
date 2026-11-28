#pragma once

#include <atomic>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <optional>

#include "Http.h"

class DiskCache
{
public:
    DiskCache(std::filesystem::path directory, int ttl)
        : m_directory(std::move(directory))
        , m_ttl(ttl)
    {
        std::filesystem::create_directories(m_directory);
    }

    std::optional<std::string> Get(const std::string& key) const
    {
        std::ifstream input(Path(key), std::ios::binary);
        std::string magic, storedKey, response;
        int64_t expires = 0;
        size_t keySize = 0, responseSize = 0;
        if (!std::getline(input, magic) || magic != "PROXY1" || !(input >> expires >> keySize >> responseSize)
            || input.get() != '\n' || keySize != key.size() || keySize > Http::kMaxHeader + 1024
            || responseSize > Http::kMaxObject + Http::kMaxHeader || expires <= std::time(nullptr))
        {
            return std::nullopt;
        }
        storedKey.resize(keySize);
        response.resize(responseSize);
        input.read(storedKey.data(), static_cast<std::streamsize>(keySize));
        input.read(response.data(), static_cast<std::streamsize>(responseSize));
        if (!input || storedKey != key || input.peek() != std::char_traits<char>::eof())
        {
            return std::nullopt;
        }
        return response;
    }

    void Put(const std::string& key, const Http::Response& response, const std::string& bytes)
    {
        int ttl = Lifetime(response);
        if (ttl <= 0)
        {
            return;
        }
        std::filesystem::path path = Path(key);
        std::filesystem::path temporary
            = path.string() + ".tmp." + std::to_string(getpid()) + "." + std::to_string(m_counter++);
        try
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            output << "PROXY1\n" << std::time(nullptr) + ttl << ' ' << key.size() << ' ' << bytes.size() << '\n';
            output.write(key.data(), static_cast<std::streamsize>(key.size()));
            output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            output.close();
            if (!output)
            {
                throw std::runtime_error("Не удалось записать кэш");
            }
            std::filesystem::rename(temporary, path);
        }
        catch (...)
        {
            std::error_code error;
            std::filesystem::remove(temporary, error);
            throw;
        }
    }

private:
    int Lifetime(const Http::Response& response) const
    {
        if (response.status != 200 || response.headers.count("set-cookie") || response.headers.count("vary")
            || response.headers.count("content-range"))
        {
            return 0;
        }
        int ttl = m_ttl;
        int maxAge = -1, sharedAge = -1;
        if (response.headers.count("cache-control"))
        {
            for (const auto& item : Http::Split(Http::Lower(response.headers.at("cache-control")), ','))
            {
                size_t equal = item.find('=');
                std::string name = Http::Trim(item.substr(0, equal));
                if (name == "no-store" || name == "no-cache" || name == "private")
                {
                    return 0;
                }
                if (name == "max-age" || name == "s-maxage")
                {
                    if (equal == std::string::npos)
                    {
                        return 0;
                    }
                    std::string value = Http::Trim(item.substr(equal + 1));
                    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
                    {
                        value = value.substr(1, value.size() - 2);
                    }
                    try
                    {
                        int age = Net::Number(value, 0, std::numeric_limits<int>::max());
                        if (name == "max-age")
                        {
                            maxAge = age;
                        }
                        else
                        {
                            sharedAge = age;
                        }
                    }
                    catch (const std::exception&)
                    {
                        return 0;
                    }
                }
            }
        }
        if (sharedAge >= 0)
        {
            ttl = std::min(ttl, sharedAge);
        }
        else if (maxAge >= 0)
        {
            ttl = std::min(ttl, maxAge);
        }
        else if (response.headers.count("expires"))
        {
            return 0; // no HTTP-date freshness calculation
        }
        if (response.headers.count("age"))
        {
            try
            {
                ttl = std::max(0, ttl - Net::Number(response.headers.at("age"), 0, std::numeric_limits<int>::max()));
            }
            catch (const std::exception&)
            {
                return 0;
            }
        }
        return ttl;
    }

    std::filesystem::path Path(const std::string& key) const
    {
        // The full key is also stored and compared: a hash collision is a miss.
        uint64_t hash = 14695981039346656037ull;
        for (unsigned char ch : key)
        {
            hash = (hash ^ ch) * 1099511628211ull;
        }
        std::ostringstream name;
        name << std::hex << std::setw(16) << std::setfill('0') << hash << ".cache";
        return m_directory / name.str();
    }

    std::filesystem::path m_directory;
    int m_ttl;
    std::atomic<uint64_t> m_counter{0};
};
