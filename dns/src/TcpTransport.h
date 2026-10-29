#pragma once

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "DnsError.h"
#include "SocketAddress.h"

class TcpTransport
{
public:
    explicit TcpTransport(std::chrono::milliseconds timeout)
        : m_timeout(timeout)
    {}

    std::vector<uint8_t> Exchange(const std::string& ip, const std::vector<uint8_t>& query) const
    {
        auto deadline = std::chrono::steady_clock::now() + m_timeout;
        SocketAddress address = SocketAddress::Parse(ip, kDnsPort);
        UniqueSocket socketFd(socket(address.GetFamily(), SOCK_STREAM, 0));
        if (!socketFd.IsValid())
        {
            throw TransportError(std::string("socket(TCP): ") + std::strerror(errno));
        }
        fcntl(socketFd.Get(), F_SETFL, fcntl(socketFd.Get(), F_GETFL) | O_NONBLOCK);
        ConnectWithTimeout(socketFd.Get(), ip, deadline);

        std::vector<uint8_t> framed;
        framed.reserve(query.size() + 2);
        framed.push_back(static_cast<uint8_t>(query.size() >> 8));
        framed.push_back(static_cast<uint8_t>(query.size() & 0xFF));
        framed.insert(framed.end(), query.begin(), query.end());
        WriteAll(socketFd.Get(), framed, deadline);

        uint8_t lengthPrefix[2];
        ReadExact(socketFd.Get(), lengthPrefix, sizeof(lengthPrefix), deadline);
        size_t length = static_cast<size_t>((lengthPrefix[0] << 8) | lengthPrefix[1]);
        if (length == 0)
        {
            throw TransportError("сервер " + ip + " прислал пустое TCP-сообщение");
        }

        std::vector<uint8_t> response(length);
        ReadExact(socketFd.Get(), response.data(), length, deadline);
        return response;
    }

private:
    void ConnectWithTimeout(int fd, const std::string& ip, std::chrono::steady_clock::time_point deadline) const
    {
        SocketAddress address = SocketAddress::Parse(ip, kDnsPort);
        if (connect(fd, address.GetData(), address.GetLength()) == 0)
        {
            return;
        }
        if (errno != EINPROGRESS)
        {
            throw TransportError("connect(TCP) " + ip + ": " + std::strerror(errno));
        }

        WaitFor(fd, POLLOUT, deadline, "установка TCP-соединения");
        int error = 0;
        socklen_t length = sizeof(error);
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length);
        if (error != 0)
        {
            throw TransportError("connect(TCP) " + ip + ": " + std::strerror(error));
        }
    }

    void WriteAll(int fd, const std::vector<uint8_t>& data, std::chrono::steady_clock::time_point deadline) const
    {
        size_t sent = 0;
        while (sent < data.size())
        {
            ssize_t written = write(fd, data.data() + sent, data.size() - sent);
            if (written > 0)
            {
                sent += static_cast<size_t>(written);
                continue;
            }
            if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            {
                WaitFor(fd, POLLOUT, deadline, "отправка по TCP");
                continue;
            }
            throw TransportError(std::string("write(TCP): ") + std::strerror(errno));
        }
    }

    void ReadExact(int fd, uint8_t* buffer, size_t size, std::chrono::steady_clock::time_point deadline) const
    {
        size_t received = 0;
        while (received < size)
        {
            ssize_t count = read(fd, buffer + received, size - received);
            if (count > 0)
            {
                received += static_cast<size_t>(count);
                continue;
            }
            if (count == 0)
            {
                throw TransportError("сервер закрыл TCP-соединение, не дослав ответ (" + std::to_string(received)
                                     + " из " + std::to_string(size) + " байт)");
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            {
                WaitFor(fd, POLLIN, deadline, "ожидание ответа по TCP");
                continue;
            }
            throw TransportError(std::string("read(TCP): ") + std::strerror(errno));
        }
    }

    void WaitFor(int fd, short events, std::chrono::steady_clock::time_point deadline, const char* operation) const
    {
        while (true)
        {
            auto remaining
                = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            if (remaining.count() <= 0)
            {
                throw TransportError(std::string("таймаут: ") + operation);
            }
            pollfd descriptor = {fd, events, 0};
            int ready = poll(&descriptor, 1, static_cast<int>(remaining.count()));
            if (ready > 0)
            {
                return;
            }
            if (ready < 0 && errno != EINTR)
            {
                throw TransportError(std::string("poll: ") + std::strerror(errno));
            }
        }
    }

    std::chrono::milliseconds m_timeout;

    static constexpr uint16_t kDnsPort = 53;
};
