#pragma once

#include <cstdint>
#include <cstring>
#include <string>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "DnsError.h"

class SocketAddress
{
public:
    static SocketAddress Parse(const std::string& ip, uint16_t port)
    {
        SocketAddress address;
        std::memset(&address.m_storage, 0, sizeof(address.m_storage));

        auto* ipv4 = reinterpret_cast<sockaddr_in*>(&address.m_storage);
        if (inet_pton(AF_INET, ip.c_str(), &ipv4->sin_addr) == 1)
        {
            ipv4->sin_family = AF_INET;
            ipv4->sin_port = htons(port);
            address.m_length = sizeof(sockaddr_in);
            return address;
        }

        auto* ipv6 = reinterpret_cast<sockaddr_in6*>(&address.m_storage);
        if (inet_pton(AF_INET6, ip.c_str(), &ipv6->sin6_addr) == 1)
        {
            ipv6->sin6_family = AF_INET6;
            ipv6->sin6_port = htons(port);
            address.m_length = sizeof(sockaddr_in6);
            return address;
        }
        throw TransportError("некорректный IP-адрес сервера: " + ip);
    }

    int GetFamily() const
    {
        return m_storage.ss_family;
    }

    const sockaddr* GetData() const
    {
        return reinterpret_cast<const sockaddr*>(&m_storage);
    }

    socklen_t GetLength() const
    {
        return m_length;
    }

private:
    sockaddr_storage m_storage;
    socklen_t m_length;
};

class UniqueSocket
{
public:
    explicit UniqueSocket(int fd)
        : m_fd(fd)
    {}

    ~UniqueSocket()
    {
        if (m_fd >= 0)
        {
            close(m_fd);
        }
    }

    UniqueSocket(const UniqueSocket&) = delete;
    UniqueSocket& operator=(const UniqueSocket&) = delete;

    int Get() const
    {
        return m_fd;
    }

    bool IsValid() const
    {
        return m_fd >= 0;
    }

private:
    int m_fd;
};
