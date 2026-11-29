#pragma once

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace Net
{
inline constexpr int kMaxPort = 65535;
inline constexpr int kPercentScale = 100;
inline constexpr int kPollIntervalMs = 200;
inline constexpr int kMillisecondsPerSecond = 1000;
inline constexpr int kMicrosecondsPerMillisecond = 1000;
inline constexpr int kKiB = 1024;

using Clock = std::chrono::steady_clock;
inline volatile std::sig_atomic_t stopped = 0;

inline void Stop(int)
{
    stopped = 1;
}

inline void InstallSignals()
{
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, Stop);
    std::signal(SIGTERM, Stop);
}

inline std::runtime_error Error(const std::string& operation)
{
    return std::runtime_error(operation + ": " + std::strerror(errno));
}

class Socket
{
public:
    explicit Socket(int fd = -1)
        : m_fd(fd)
    {
    }

    ~Socket()
    {
        if (m_fd >= 0)
        {
            close(m_fd);
        }
    }

    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    Socket(Socket&& other) noexcept
        : m_fd(std::exchange(other.m_fd, -1))
    {
    }

    int Get() const
    {
        return m_fd;
    }

private:
    int m_fd;
};

inline int Number(const std::string& text, int minimum, int maximum)
{
    size_t end = 0;
    long long value;
    try
    {
        value = std::stoll(text, &end);
    }
    catch (const std::exception&)
    {
        throw std::runtime_error("Некорректное число: " + text);
    }
    if (end != text.size() || value < minimum || value > maximum)
    {
        throw std::runtime_error("Число вне диапазона: " + text);
    }
    return static_cast<int>(value);
}

inline sockaddr_in Resolve(const std::string& host, int port, int type = SOCK_DGRAM)
{
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = type;
    addrinfo* result = nullptr;
    int status = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &result);
    if (status != 0)
    {
        throw std::runtime_error("getaddrinfo: " + std::string(gai_strerror(status)));
    }
    sockaddr_in address = *reinterpret_cast<sockaddr_in*>(result->ai_addr);
    freeaddrinfo(result);
    return address;
}

inline bool SamePeer(const sockaddr_in& a, const sockaddr_in& b)
{
    return a.sin_family == b.sin_family && a.sin_port == b.sin_port && a.sin_addr.s_addr == b.sin_addr.s_addr;
}

inline std::string Peer(const sockaddr_in& address)
{
    char ip[INET_ADDRSTRLEN]{};
    inet_ntop(AF_INET, &address.sin_addr, ip, sizeof(ip));
    return std::string(ip) + ":" + std::to_string(ntohs(address.sin_port));
}

inline Socket Create(int type)
{
    Socket fd(socket(AF_INET, type, 0));
    if (fd.Get() < 0)
    {
        throw Error("socket");
    }
    return fd;
}

inline void Bind(int fd, int port, bool loopback = false)
{
    int reuse = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(loopback ? INADDR_LOOPBACK : INADDR_ANY);
    if (bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0)
    {
        throw Error("bind");
    }
}

inline bool Wait(int fd, short events, Clock::time_point deadline)
{
    while (!stopped)
    {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (left <= 0)
        {
            return false;
        }
        pollfd descriptor{fd, events, 0};
        int ready = poll(&descriptor, 1, static_cast<int>(std::min<int64_t>(left + 1, kPollIntervalMs)));
        if (ready < 0 && errno != EINTR)
        {
            throw Error("poll");
        }
        if (ready > 0)
        {
            if (descriptor.revents & POLLNVAL)
            {
                throw std::runtime_error("Закрытый сокет");
            }
            return true;
        }
    }
    return false;
}

inline void SendDatagram(int fd, const sockaddr_in& peer, const std::string& data)
{
    ssize_t size;
    do
    {
        size = sendto(fd, data.data(), data.size(), 0, reinterpret_cast<const sockaddr*>(&peer), sizeof(peer));
    } while (size < 0 && errno == EINTR);
    if (size != static_cast<ssize_t>(data.size()))
    {
        throw Error("sendto");
    }
}

inline void NonBlocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
    {
        throw Error("fcntl");
    }
}

inline Socket Connect(const std::string& host, int port, Clock::time_point deadline)
{
    auto address = Resolve(host, port, SOCK_STREAM);
    Socket fd = Create(SOCK_STREAM);
    NonBlocking(fd.Get());
    if (connect(fd.Get(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0)
    {
        if (errno != EINPROGRESS)
        {
            throw Error("connect");
        }
        if (!Wait(fd.Get(), POLLOUT, deadline))
        {
            throw std::runtime_error("Тайм-аут connect");
        }
        int error = 0;
        socklen_t length = sizeof(error);
        if (getsockopt(fd.Get(), SOL_SOCKET, SO_ERROR, &error, &length) < 0)
        {
            throw Error("getsockopt");
        }
        if (error != 0)
        {
            errno = error;
            throw Error("connect");
        }
    }
    return fd;
}

inline void SendAll(int fd, const std::string& data, Clock::time_point deadline)
{
    size_t offset = 0;
    while (offset < data.size())
    {
        if (!Wait(fd, POLLOUT, deadline))
        {
            throw std::runtime_error("Тайм-аут send");
        }
        ssize_t sent = send(fd, data.data() + offset, data.size() - offset, 0);
        if (sent < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
        {
            continue;
        }
        if (sent <= 0)
        {
            throw Error("send");
        }
        offset += static_cast<size_t>(sent);
    }
}
} // namespace Net
