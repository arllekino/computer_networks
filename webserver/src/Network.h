#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "FileDescriptor.h"
#include "Logger.h"

class Network
{
public:
    static FileDescriptor CreateListeningSocket(uint16_t port)
    {
        FileDescriptor socketFd(socket(AF_INET, SOCK_STREAM, 0));
        if (!socketFd.IsValid())
        {
            throw MakeError("socket");
        }
        Logger::Info("Слушающий сокет создан (fd " + std::to_string(socketFd.Get()) + ")");

        int enable = 1;
        setsockopt(socketFd.Get(), SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        address.sin_port = htons(port);
        if (bind(socketFd.Get(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0)
        {
            throw MakeError("bind на порт " + std::to_string(port));
        }
        Logger::Info("Сокет привязан к порту " + std::to_string(port));

        if (listen(socketFd.Get(), SOMAXCONN) < 0)
        {
            throw MakeError("listen");
        }
        Logger::Info("Ожидание подключений (listen, backlog " + std::to_string(SOMAXCONN) + ")");
        return socketFd;
    }

    static FileDescriptor Accept(int listenFd, std::string& peer)
    {
        while (true)
        {
            sockaddr_in address{};
            socklen_t length = sizeof(address);
            int fd = accept(listenFd, reinterpret_cast<sockaddr*>(&address), &length);
            if (fd >= 0)
            {
                char ip[INET_ADDRSTRLEN] = {};
                inet_ntop(AF_INET, &address.sin_addr, ip, sizeof(ip));
                peer = std::string(ip) + ":" + std::to_string(ntohs(address.sin_port));
                return FileDescriptor(fd);
            }
            if (errno == EINTR || errno == ECONNABORTED)
            {
                continue;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK)
            {
                Logger::Error(std::string("accept: ") + std::strerror(errno));
            }
            return FileDescriptor();
        }
    }

    static void SetNonBlocking(int fd, bool isNonBlocking)
    {
        int flags = fcntl(fd, F_GETFL);
        flags = isNonBlocking ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
        if (fcntl(fd, F_SETFL, flags) < 0)
        {
            throw MakeError("fcntl");
        }
    }

    static bool WriteAll(int fd, const char* data, size_t size)
    {
        size_t sent = 0;
        while (sent < size)
        {
            ssize_t written = write(fd, data + sent, size - sent);
            if (written < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                return false;
            }
            sent += static_cast<size_t>(written);
        }
        return true;
    }

private:
    static std::runtime_error MakeError(const std::string& operation)
    {
        return std::runtime_error(operation + ": " + std::strerror(errno));
    }
};
