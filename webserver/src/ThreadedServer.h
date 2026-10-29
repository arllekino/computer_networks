#pragma once

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <thread>

#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "FileDescriptor.h"
#include "HttpRequest.h"
#include "HttpResponse.h"
#include "Logger.h"
#include "Network.h"
#include "RequestHandler.h"
#include "ServerConfig.h"
#include "ShutdownSignal.h"

class ThreadedServer
{
public:
    ThreadedServer(const ServerConfig& config, const RequestHandler& handler, ShutdownSignal& signal)
        : m_config(config)
        , m_handler(handler)
        , m_signal(signal)
        , m_isShuttingDown(false)
        , m_requestCount(0)
    {}

    void Run()
    {
        FileDescriptor listener = Network::CreateListeningSocket(m_config.port);
        Logger::Info("Многопоточный сервер запущен (поток на подключение): http://localhost:"
                     + std::to_string(m_config.port) + "/, корень " + m_handler.GetRoot() + ". Ctrl+C - остановка");

        uint64_t threadIndex = 0;
        while (true)
        {
            pollfd fds[2] = {{listener.Get(), POLLIN, 0}, {m_signal.GetReadFd(), POLLIN, 0}};
            if (poll(fds, 2, -1) < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                Logger::Error(std::string("poll: ") + std::strerror(errno));
                break;
            }
            if (fds[1].revents & POLLIN)
            {
                m_signal.Consume();
                break;
            }
            if (!(fds[0].revents & POLLIN))
            {
                continue;
            }

            std::string peer;
            FileDescriptor client = Network::Accept(listener.Get(), peer);
            if (!client.IsValid())
            {
                continue;
            }
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_activeSockets.insert(client.Get());
            }
            Logger::Verbose("Подключение " + peer + " (fd " + std::to_string(client.Get()) + "), запускаю поток");
            std::thread(&ThreadedServer::ServeClient, this, std::move(client), peer, ++threadIndex).detach();
        }

        listener.Reset();
        Logger::Info("Получен сигнал остановки: новые подключения не принимаются, дожидаюсь потоков (до "
                     + std::to_string(m_config.shutdownTimeoutSeconds) + " с)");
        WaitForWorkers();
        Logger::Info("Сервер остановлен: обработано запросов " + std::to_string(m_requestCount)
                     + ", все сокеты закрыты");
    }

private:
    void ServeClient(FileDescriptor client, std::string peer, uint64_t threadIndex)
    {
        Logger::SetThreadName("thread-" + std::to_string(threadIndex));
        int fd = client.Get();
        Network::SetNonBlocking(fd, false);
        timeval timeout{};
        timeout.tv_sec = m_config.idleTimeoutSeconds;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

        std::string input;
        uint64_t requests = 0;
        char buffer[kReadChunkSize];
        bool isOpen = true;
        while (isOpen)
        {
            HttpRequest request;
            HttpParser::Result result = HttpParser::Parse(input, request);
            if (result == HttpParser::Result::Incomplete)
            {
                ssize_t received = read(fd, buffer, sizeof(buffer));
                if (received > 0)
                {
                    input.append(buffer, static_cast<size_t>(received));
                    continue;
                }
                if (received < 0 && errno == EINTR)
                {
                    continue;
                }
                break;
            }

            HttpResponse response;
            std::string requestLine = "<некорректный запрос>";
            if (result == HttpParser::Result::Complete)
            {
                requestLine = request.GetRequestLine();
                response = m_handler.Handle(request);
            }
            else
            {
                response = HttpResponse::MakeError(result == HttpParser::Result::TooLarge ? 431 : 400, false);
            }
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_isShuttingDown)
                {
                    response.keepAlive = false;
                }
            }

            uint64_t bytesSent = 0;
            isOpen = SendResponse(fd, response, bytesSent) && response.keepAlive;
            ++requests;
            Logger::Verbose(peer + " \"" + requestLine + "\" " + std::to_string(response.status) + " "
                            + std::to_string(bytesSent) + " байт "
                            + response.contentType.substr(0, response.contentType.find(';')));
        }

        Logger::Verbose("Соединение " + peer + " закрыто");

        std::lock_guard<std::mutex> lock(m_mutex);
        m_activeSockets.erase(fd);
        client.Reset();
        m_requestCount += requests;
        m_workersDone.notify_all();
    }

    bool SendResponse(int fd, const HttpResponse& response, uint64_t& bytesSent)
    {
        std::string header = response.BuildHeader();
        if (!response.isHead)
        {
            header += response.body;
        }
        if (!Network::WriteAll(fd, header.data(), header.size()))
        {
            return false;
        }
        bytesSent = header.size();

        if (!response.file.IsValid())
        {
            return true;
        }
        uint64_t remaining = response.GetBodyBytesToSend();
        char chunk[kFileChunkSize];
        while (remaining > 0)
        {
            ssize_t received = read(response.file.Get(), chunk, std::min<uint64_t>(sizeof(chunk), remaining));
            if (received <= 0 || !Network::WriteAll(fd, chunk, static_cast<size_t>(received)))
            {
                return false;
            }
            remaining -= static_cast<uint64_t>(received);
            bytesSent += static_cast<uint64_t>(received);
        }
        return true;
    }

    void WaitForWorkers()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_isShuttingDown = true;
        for (int fd : m_activeSockets)
        {
            shutdown(fd, SHUT_RD);
        }

        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(m_config.shutdownTimeoutSeconds);
        if (!m_workersDone.wait_until(lock, deadline, [this]
        {
            return m_activeSockets.empty();
        }))
        {
            Logger::Info("Таймаут остановки: разрываю " + std::to_string(m_activeSockets.size()) + " соединений");
            for (int fd : m_activeSockets)
            {
                shutdown(fd, SHUT_RDWR);
            }
            m_workersDone.wait(lock, [this]
            {
                return m_activeSockets.empty();
            });
        }
    }

    const ServerConfig& m_config;
    const RequestHandler& m_handler;
    ShutdownSignal& m_signal;

    std::mutex m_mutex;
    std::condition_variable m_workersDone;
    std::set<int> m_activeSockets;
    bool m_isShuttingDown;
    uint64_t m_requestCount;

    static constexpr size_t kReadChunkSize = 16 * 1024;
    static constexpr size_t kFileChunkSize = 64 * 1024;
};
