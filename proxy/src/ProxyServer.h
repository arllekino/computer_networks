#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "DiskCache.h"
#include "ProxyConfig.h"

class ProxyServer
{
public:
    explicit ProxyServer(ProxyConfig config)
        : m_config(std::move(config))
        , m_cache(m_config.cache, m_config.ttl)
    {
    }

    void Run()
    {
        auto listener = Net::Create(SOCK_STREAM);
        Net::Bind(listener.Get(), m_config.port, true);
        Net::NonBlocking(listener.Get());
        if (listen(listener.Get(), kListenBacklog) < 0)
        {
            throw Net::Error("listen");
        }
        std::vector<std::thread> workers;

        try
        {
            for (int i = 0; i < m_config.workers; ++i)
            {
                workers.emplace_back(
                    [this]
                    {
                        Worker();
                    });
            }
            Log("Proxy http://127.0.0.1:" + std::to_string(m_config.port)
                + ", workers=" + std::to_string(m_config.workers));
            while (!Net::stopped)
            {
                if (!Net::Wait(listener.Get(), POLLIN,
                               Net::Clock::now() + std::chrono::milliseconds(kAcceptPollIntervalMs)))
                {
                    continue;
                }
                Net::Socket client(accept(listener.Get(), nullptr, nullptr));
                if (client.Get() < 0)
                {
                    if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                    {
                        continue;
                    }
                    throw Net::Error("accept");
                }
                Net::NonBlocking(client.Get());
                std::lock_guard<std::mutex> lock(m_queueMutex);
                if (m_queue.size() >= kMaxQueuedClients)
                {
                    ++m_rejected;
                    continue;
                }
                m_queue.push_back(std::move(client));
                m_condition.notify_one();
            }
        }
        catch (...)
        {
            StopWorkers(workers);
            throw;
        }
        StopWorkers(workers);
        Log("Статистика: запросов=" + std::to_string(m_requests) + " HIT=" + std::to_string(m_hits)
            + " MISS=" + std::to_string(m_misses) + " ошибок=" + std::to_string(m_errors)
            + " отклонено=" + std::to_string(m_rejected));
    }

private:
    static constexpr int kListenBacklog = 64;
    static constexpr size_t kMaxQueuedClients = 64;
    static constexpr int kAcceptPollIntervalMs = 200;
    static constexpr int kErrorResponseTimeoutMs = 200;

    void Log(const std::string& message)
    {
        std::lock_guard<std::mutex> lock(m_logMutex);
        std::cout << message << std::endl;
    }

    void Worker()
    {
        while (true)
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            m_condition.wait(lock,
                             [this]
                             {
                                 return m_finished || !m_queue.empty();
                             });
            if (m_finished)
            {
                return;
            }
            Net::Socket client(std::move(m_queue.front()));
            m_queue.pop_front();
            lock.unlock();
            Serve(client.Get());
        }
    }

    void StopWorkers(std::vector<std::thread>& workers)
    {
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            m_finished = true;
            m_queue.clear();
        }
        m_condition.notify_all();
        for (auto& worker : workers)
        {
            worker.join();
        }
    }

    void Serve(int client)
    {
        auto started = Net::Clock::now();
        auto deadline = started + std::chrono::milliseconds(m_config.timeoutMs);
        ++m_requests;
        try
        {
            auto request = Http::ReadRequest(client, deadline);
            Log("GET " + request.authority + request.path);
            std::optional<std::string> cached;
            try
            {
                if (request.readCache)
                {
                    cached = m_cache.Get(request.key);
                }
            }
            catch (const std::exception& error)
            {
                Log("CACHE READ: " + std::string(error.what()));
            }
            std::string response;
            if (cached)
            {
                ++m_hits;
                Log("HIT " + request.authority + request.path);
                response = std::move(*cached);
            }
            else
            {
                ++m_misses;
                Log("MISS " + request.authority + request.path);
                auto fetched = Http::Fetch(request, deadline);
                response = fetched.Encode();
                if (request.writeCache)
                {
                    try
                    {
                        m_cache.Put(request.key, fetched, response);
                    }
                    catch (const std::exception& error)
                    {
                        Log("CACHE WRITE: " + std::string(error.what()));
                    }
                }
            }
            Net::SendAll(client, response, deadline);
            Log("DONE bytes=" + std::to_string(response.size()) + " ms="
                + std::to_string(
                    std::chrono::duration_cast<std::chrono::milliseconds>(Net::Clock::now() - started).count()));
        }
        catch (const std::exception& error)
        {
            ++m_errors;
            auto* httpError = dynamic_cast<const HttpError*>(&error);
            int status = httpError ? httpError->status : Http::kBadGateway;
            std::string reason = status == Http::kBadRequest       ? "Bad Request"
                                 : status == Http::kNotImplemented ? "Not Implemented"
                                 : status == Http::kGatewayTimeout ? "Gateway Timeout"
                                                                   : "Bad Gateway";
            Log("ERROR " + std::to_string(status) + " " + error.what());
            try
            {
                Net::SendAll(
                    client,
                    Http::Response{status, reason, {{"content-type", "text/plain; charset=utf-8"}}, reason + "\n"}
                        .Encode(),
                    Net::Clock::now() + std::chrono::milliseconds(kErrorResponseTimeoutMs));
            }
            catch (const std::exception&)
            {
            }
        }
    }

    ProxyConfig m_config;
    DiskCache m_cache;
    std::mutex m_queueMutex;
    std::mutex m_logMutex;
    std::condition_variable m_condition;
    std::deque<Net::Socket> m_queue;
    bool m_finished = false;
    std::atomic<uint64_t> m_requests{0}, m_hits{0}, m_misses{0}, m_errors{0}, m_rejected{0};
};
