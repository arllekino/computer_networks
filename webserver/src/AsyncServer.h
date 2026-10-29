#pragma once

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <unistd.h>

#include "FileDescriptor.h"
#include "HttpRequest.h"
#include "HttpResponse.h"
#include "Logger.h"
#include "Network.h"
#include "Poller.h"
#include "RequestHandler.h"
#include "ServerConfig.h"
#include "ShutdownSignal.h"

class AsyncServer
{
public:
    AsyncServer(const ServerConfig& config, const RequestHandler& handler, ShutdownSignal& signal)
        : m_config(config)
        , m_handler(handler)
        , m_signal(signal)
        , m_isShuttingDown(false)
        , m_requestCount(0)
    {}

    void Run()
    {
        m_listener = Network::CreateListeningSocket(m_config.port);
        Network::SetNonBlocking(m_listener.Get(), true);
        m_poller.Watch(m_listener.Get(), true, false);
        m_poller.Watch(m_signal.GetReadFd(), true, false);
        Logger::Info(std::string("Асинхронный сервер запущен (") + Poller::GetBackendName() + "): http://localhost:"
                     + std::to_string(m_config.port) + "/, корень " + m_handler.GetRoot() + ". Ctrl+C - остановка");

        while (!m_isShuttingDown || !m_connections.empty())
        {
            for (const Poller::Event& event : m_poller.Wait(ComputeWaitTimeout()))
            {
                if (event.fd == m_signal.GetReadFd())
                {
                    HandleShutdownSignal();
                    continue;
                }
                if (m_listener.IsValid() && event.fd == m_listener.Get())
                {
                    AcceptClients();
                    continue;
                }

                auto found = m_connections.find(event.fd);
                if (found == m_connections.end())
                {
                    continue;
                }
                Connection& connection = *found->second;
                if (event.isReadable && connection.state == State::Reading)
                {
                    HandleReadable(connection);
                }
                else if (connection.state == State::Writing)
                {
                    HandleWritable(connection);
                }
            }
            CloseIdleConnections();
        }

        Logger::Info("Сервер остановлен: обработано запросов " + std::to_string(m_requestCount)
                     + ", все сокеты закрыты");
    }

private:
    using Clock = std::chrono::steady_clock;

    enum class State
    {
        Reading,
        Writing,
    };

    struct Connection
    {
        FileDescriptor socket;
        std::string peer;
        State state = State::Reading;
        std::string input;
        std::string output;
        size_t outputOffset = 0;
        HttpResponse response;
        std::string requestLine;
        uint64_t fileRemaining = 0;
        uint64_t bytesSent = 0;
        Clock::time_point lastActivity;
    };

    void AcceptClients()
    {
        while (true)
        {
            std::string peer;
            FileDescriptor client = Network::Accept(m_listener.Get(), peer);
            if (!client.IsValid())
            {
                return;
            }

            int fd = client.Get();
            Network::SetNonBlocking(fd, true);
            auto connection = std::make_unique<Connection>();
            connection->socket = std::move(client);
            connection->peer = peer;
            connection->lastActivity = Clock::now();

            m_poller.Watch(fd, true, false);
            m_connections[fd] = std::move(connection);
            Logger::Verbose("Подключение " + peer + " (fd " + std::to_string(fd) + ")");
        }
    }

    void HandleReadable(Connection& connection)
    {
        char buffer[kReadChunkSize];
        while (true)
        {
            ssize_t received = read(connection.socket.Get(), buffer, sizeof(buffer));
            if (received > 0)
            {
                connection.input.append(buffer, static_cast<size_t>(received));
                connection.lastActivity = Clock::now();
                if (connection.input.size() > HttpParser::kMaxHeaderSize)
                {
                    break;
                }
                continue;
            }
            if (received == 0)
            {
                Logger::Verbose("Клиент " + connection.peer + " закрыл соединение");
                CloseConnection(connection.socket.Get());
                return;
            }
            if (errno == EINTR)
            {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                break;
            }
            Logger::Error("read " + connection.peer + ": " + std::strerror(errno));
            CloseConnection(connection.socket.Get());
            return;
        }
        ProcessInput(connection);
    }

    void HandleWritable(Connection& connection)
    {
        int fd = connection.socket.Get();
        while (true)
        {
            if (connection.outputOffset == connection.output.size())
            {
                if (connection.fileRemaining == 0)
                {
                    FinishResponse(connection);
                    return;
                }
                if (!RefillOutput(connection))
                {
                    CloseConnection(fd);
                    return;
                }
            }

            ssize_t written = write(fd, connection.output.data() + connection.outputOffset,
                                    connection.output.size() - connection.outputOffset);
            if (written > 0)
            {
                connection.outputOffset += static_cast<size_t>(written);
                connection.bytesSent += static_cast<uint64_t>(written);
                connection.lastActivity = Clock::now();
                continue;
            }
            if (written < 0 && errno == EINTR)
            {
                continue;
            }
            if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            {
                return;
            }
            Logger::Verbose("Клиент " + connection.peer + " перестал принимать данные: " + std::strerror(errno));
            CloseConnection(fd);
            return;
        }
    }

    void ProcessInput(Connection& connection)
    {
        HttpRequest request;
        HttpParser::Result result = HttpParser::Parse(connection.input, request);
        if (result == HttpParser::Result::Incomplete)
        {
            return;
        }
        if (result != HttpParser::Result::Complete)
        {
            int status = result == HttpParser::Result::TooLarge ? 431 : 400;
            connection.requestLine = "<некорректный запрос>";
            StartResponse(connection, HttpResponse::MakeError(status, false));
            return;
        }

        connection.requestLine = request.GetRequestLine();
        HttpResponse response = m_handler.Handle(request);
        if (m_isShuttingDown)
        {
            response.keepAlive = false;
        }
        StartResponse(connection, std::move(response));
    }

    void StartResponse(Connection& connection, HttpResponse response)
    {
        connection.response = std::move(response);
        connection.output = connection.response.BuildHeader();
        if (!connection.response.isHead)
        {
            connection.output += connection.response.body;
        }
        connection.outputOffset = 0;
        connection.bytesSent = 0;
        connection.fileRemaining = connection.response.file.IsValid() ? connection.response.GetBodyBytesToSend() : 0;
        connection.state = State::Writing;

        m_poller.Watch(connection.socket.Get(), false, true);
        HandleWritable(connection);
    }

    bool RefillOutput(Connection& connection)
    {
        size_t chunkSize = static_cast<size_t>(std::min<uint64_t>(kFileChunkSize, connection.fileRemaining));
        connection.output.resize(chunkSize);
        ssize_t received = read(connection.response.file.Get(), &connection.output[0], chunkSize);
        if (received <= 0)
        {
            Logger::Error("чтение файла для " + connection.peer + " прервалось");
            return false;
        }
        connection.output.resize(static_cast<size_t>(received));
        connection.outputOffset = 0;
        connection.fileRemaining -= static_cast<uint64_t>(received);
        return true;
    }

    void FinishResponse(Connection& connection)
    {
        ++m_requestCount;
        const HttpResponse& response = connection.response;
        Logger::Verbose(connection.peer + " \"" + connection.requestLine + "\" " + std::to_string(response.status) + " "
                        + std::to_string(connection.bytesSent) + " байт "
                        + response.contentType.substr(0, response.contentType.find(';')));

        int fd = connection.socket.Get();
        if (!response.keepAlive || m_isShuttingDown)
        {
            CloseConnection(fd);
            return;
        }

        connection.state = State::Reading;
        connection.response = HttpResponse();
        connection.output.clear();
        m_poller.Watch(fd, true, false);
        if (!connection.input.empty())
        {
            ProcessInput(connection);
        }
    }

    void CloseConnection(int fd)
    {
        m_poller.Remove(fd);
        m_connections.erase(fd);
    }

    void CloseIdleConnections()
    {
        Clock::time_point now = Clock::now();
        auto idleTimeout = std::chrono::seconds(m_config.idleTimeoutSeconds);
        bool isShutdownExpired = m_isShuttingDown && now >= m_shutdownDeadline;

        std::vector<int> expired;
        for (const auto& entry : m_connections)
        {
            const Connection& connection = *entry.second;
            bool isIdle = now - connection.lastActivity >= idleTimeout;
            bool isWaitingForRequest = m_isShuttingDown && connection.state == State::Reading;
            if (isIdle || isWaitingForRequest || isShutdownExpired)
            {
                expired.push_back(entry.first);
            }
        }
        for (int fd : expired)
        {
            Logger::Verbose("Закрываю неактивное соединение " + m_connections[fd]->peer);
            CloseConnection(fd);
        }
    }

    void HandleShutdownSignal()
    {
        m_signal.Consume();
        if (m_isShuttingDown)
        {
            Logger::Info("Повторный сигнал: разрываю " + std::to_string(m_connections.size()) + " соединений");
            m_connections.clear();
            return;
        }

        m_isShuttingDown = true;
        m_shutdownDeadline = Clock::now() + std::chrono::seconds(m_config.shutdownTimeoutSeconds);
        m_poller.Remove(m_listener.Get());
        m_listener.Reset();
        Logger::Info("Получен сигнал остановки: новые подключения не принимаются, "
                     "дожидаюсь отправки начатых ответов (до "
                     + std::to_string(m_config.shutdownTimeoutSeconds) + " с)");
    }

    int ComputeWaitTimeout() const
    {
        if (m_connections.empty())
        {
            return -1;
        }

        Clock::time_point wakeAt = Clock::time_point::max();
        for (const auto& entry : m_connections)
        {
            wakeAt = std::min(wakeAt, entry.second->lastActivity + std::chrono::seconds(m_config.idleTimeoutSeconds));
        }
        if (m_isShuttingDown)
        {
            wakeAt = std::min(wakeAt, m_shutdownDeadline);
        }

        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(wakeAt - Clock::now()).count();
        return static_cast<int>(std::max<long long>(remaining + 1, 0));
    }

    const ServerConfig& m_config;
    const RequestHandler& m_handler;
    ShutdownSignal& m_signal;
    Poller m_poller;
    FileDescriptor m_listener;
    std::unordered_map<int, std::unique_ptr<Connection>> m_connections;
    bool m_isShuttingDown;
    Clock::time_point m_shutdownDeadline;
    uint64_t m_requestCount;

    static constexpr size_t kReadChunkSize = 16 * 1024;
    static constexpr size_t kFileChunkSize = 64 * 1024;
};
