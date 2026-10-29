#pragma once

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <poll.h>
#include <unistd.h>

#include "DnsError.h"
#include "SocketAddress.h"

class UdpTransport
{
public:
    explicit UdpTransport(std::chrono::milliseconds timeout)
        : m_timeout(timeout)
    {}

    std::vector<uint8_t> Exchange(const std::string& ip, const std::vector<uint8_t>& query, uint16_t id) const
    {
        SocketAddress address = SocketAddress::Parse(ip, kDnsPort);
        UniqueSocket socketFd(socket(address.GetFamily(), SOCK_DGRAM, 0));
        if (!socketFd.IsValid())
        {
            throw TransportError(std::string("socket(UDP): ") + std::strerror(errno));
        }

        if (connect(socketFd.Get(), address.GetData(), address.GetLength()) < 0)
        {
            throw TransportError("connect(UDP) " + ip + ": " + std::strerror(errno));
        }
        if (write(socketFd.Get(), query.data(), query.size()) != static_cast<ssize_t>(query.size()))
        {
            throw TransportError("write(UDP) " + ip + ": " + std::strerror(errno));
        }

        auto deadline = std::chrono::steady_clock::now() + m_timeout;
        std::vector<uint8_t> buffer(kMaxDatagramSize);
        while (true)
        {
            auto remaining
                = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            if (remaining.count() <= 0)
            {
                throw TransportError(
                    "сервер " + ip + " молчит дольше " + std::to_string(m_timeout.count()) + " мс (UDP)");
            }

            pollfd descriptor = {socketFd.Get(), POLLIN, 0};
            int ready = poll(&descriptor, 1, static_cast<int>(remaining.count()));
            if (ready < 0 && errno == EINTR)
            {
                continue;
            }
            if (ready <= 0)
            {
                continue;
            }

            ssize_t received = read(socketFd.Get(), buffer.data(), buffer.size());
            if (received < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                throw TransportError("read(UDP) " + ip + ": " + std::strerror(errno));
            }
            if (received < 2 || ((buffer[0] << 8) | buffer[1]) != id)
            {
                continue;
            }
            buffer.resize(static_cast<size_t>(received));
            return buffer;
        }
    }

private:
    std::chrono::milliseconds m_timeout;

    static constexpr uint16_t kDnsPort = 53;
    static constexpr size_t kMaxDatagramSize = 65535;
};
