#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <future>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>

#include "DiskCache.h"
#include "Packet.h"
#include "ReceivedFile.h"

extern char** environ;
using namespace std::chrono_literals;

namespace
{
struct TemporaryDirectory
{
    std::filesystem::path path;
    TemporaryDirectory()
    {
        char pattern[] = "/tmp/network-tests-XXXXXX";
        auto* result = mkdtemp(pattern);
        if (!result)
        {
            throw Net::Error("mkdtemp");
        }
        path = result;
    }
    ~TemporaryDirectory()
    {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

std::string Read(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

void Write(const std::filesystem::path& path, const std::string& bytes)
{
    std::ofstream output(path, std::ios::binary);
    output << bytes;
    if (!output)
    {
        throw std::runtime_error("write failed");
    }
}

int Port(int type = SOCK_DGRAM)
{
    auto fd = Net::Create(type);
    Net::Bind(fd.Get(), 0, true);
    sockaddr_in address{};
    socklen_t size = sizeof(address);
    if (getsockname(fd.Get(), reinterpret_cast<sockaddr*>(&address), &size) < 0)
    {
        throw Net::Error("getsockname");
    }
    return ntohs(address.sin_port);
}

class Process
{
public:
    Process(std::vector<std::string> args, const std::string& ready = {})
    {
        auto path = m_directory.path / "output";
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, path.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0600);
        posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
        std::vector<char*> argv;
        for (auto& argument : args)
        {
            argv.push_back(argument.data());
        }
        argv.push_back(nullptr);
        int status = posix_spawn(&m_pid, argv.front(), &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        if (status)
        {
            throw std::runtime_error("posix_spawn failed: " + std::to_string(status));
        }
        if (!ready.empty())
        {
            auto deadline = Net::Clock::now() + 4s;
            while (Text().find(ready) == std::string::npos)
            {
                if (Net::Clock::now() > deadline)
                {
                    Stop();
                    throw std::runtime_error("Server startup failed: " + Text());
                }
                std::this_thread::sleep_for(5ms);
            }
        }
    }
    ~Process()
    {
        Stop();
    }
    std::string Text() const
    {
        return Read(m_directory.path / "output");
    }
    int Wait()
    {
        auto deadline = Net::Clock::now() + 15s;
        int status = 0;
        while (waitpid(m_pid, &status, WNOHANG) == 0)
        {
            if (Net::Clock::now() > deadline)
            {
                throw std::runtime_error("Process timeout: " + Text());
            }
            std::this_thread::sleep_for(5ms);
        }
        m_pid = -1;
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
    void Stop()
    {
        if (m_pid > 0)
        {
            kill(m_pid, SIGTERM);
            auto deadline = Net::Clock::now() + 2s;
            int status;
            while (waitpid(m_pid, &status, WNOHANG) == 0)
            {
                if (Net::Clock::now() > deadline)
                {
                    kill(m_pid, SIGKILL);
                    waitpid(m_pid, &status, 0);
                    break;
                }
                std::this_thread::sleep_for(5ms);
            }
            m_pid = -1;
        }
    }

private:
    TemporaryDirectory m_directory;
    pid_t m_pid = -1;
};

std::string Ping(int port, const std::vector<std::string>& options = {})
{
    std::vector<std::string> args
        = {udp_pinger_client_PATH, "localhost", std::to_string(port), "--interval-ms", "2", "--timeout-ms", "40"};
    args.insert(args.end(), options.begin(), options.end());
    Process client(args);
    REQUIRE(client.Wait() == 0);
    return client.Text();
}
} // namespace

TEST_CASE("RDTP transmits binary and empty files despite loss and corruption", "[rdtp]")
{
    TemporaryDirectory directory;
    std::string data;
    SECTION("empty") {}
    SECTION("large")
    {
        data.resize(2 * 1024 * 1024);
        for (size_t i = 0; i < data.size(); ++i)
        {
            data[i] = static_cast<char>(i);
        }
    }
    SECTION("loss and corruption")
    {
        data.resize(32768, '\x81');
    }
    Write(directory.path / "source", data);
    int port = Port();
    bool loss = data.size() == 32768;
    Process receiver({rdt_receiver_PATH, std::to_string(port), (directory.path / "destination").string(), "--linger-ms",
                      "250", "--loss", loss ? "30" : "0", "--delay-ms", "15", "--seed", "17"},
                     "Ожидание START");
    Process sender({rdt_sender_PATH, "localhost", std::to_string(port), (directory.path / "source").string(), "--loss",
                    loss ? "30" : "0", "--corrupt", loss ? "5" : "0", "--delay-ms", "15", "--seed", "42",
                    "--timeout-ms", "60"});
    INFO(sender.Text());
    REQUIRE(sender.Wait() == 0);
    REQUIRE(receiver.Wait() == 0);
    REQUIRE(Read(directory.path / "destination") == data);
}

TEST_CASE("RDTP failed transfer preserves destination", "[rdtp]")
{
    TemporaryDirectory directory;
    Write(directory.path / "source", "new");
    Write(directory.path / "destination", "original");
    int port = Port();
    Process receiver({rdt_receiver_PATH, std::to_string(port), (directory.path / "destination").string(), "--loss",
                      "100", "--idle-ms", "200"},
                     "Ожидание START");
    Process sender({rdt_sender_PATH, "localhost", std::to_string(port), (directory.path / "source").string(),
                    "--retries", "3", "--timeout-ms", "10"});
    REQUIRE(sender.Wait() == 1);
    REQUIRE(receiver.Wait() == 1);
    REQUIRE(Read(directory.path / "destination") == "original");
}

TEST_CASE("RDTP rejects damaged and truncated datagrams", "[rdtp]")
{
    auto bytes = Packet{PacketType::Data, 42, 7, std::string("a\0b", 3)}.Encode();
    REQUIRE(Packet::Decode(bytes)->payload == std::string("a\0b", 3));
    for (size_t i = 0; i < bytes.size(); ++i)
    {
        auto damaged = bytes;
        damaged[i] ^= 1;
        REQUIRE_FALSE(Packet::Decode(damaged));
        REQUIRE_FALSE(Packet::Decode(bytes.substr(0, i)));
    }
}

TEST_CASE("Pinger reports replies, loss and unavailable server", "[ping]")
{
    int port = Port();
    SECTION("echo")
    {
        Process server({udp_pinger_server_PATH, std::to_string(port)}, "server port=");
        auto output = Ping(port);
        REQUIRE(output.find("Получено: 10, Потеряно: 0") != std::string::npos);
        REQUIRE(output.find("RTT: мин") != std::string::npos);
    }
    SECTION("loss")
    {
        Process server({udp_pinger_server_PATH, std::to_string(port), "--loss", "30", "--seed", "42"}, "server port=");
        auto output = Ping(port);
        REQUIRE(output.find("Request timed out") != std::string::npos);
        REQUIRE(output.find("Ответ от сервера") != std::string::npos);
    }
    SECTION("unavailable")
    {
        auto output = Ping(port);
        REQUIRE(output.find("Получено: 0, Потеряно: 10") != std::string::npos);
        REQUIRE(output.find("RTT: мин") == std::string::npos);
    }
}

TEST_CASE("Heartbeat detects death and recovery of the same peer", "[ping]")
{
    int port = Port();
    Process server({udp_pinger_server_PATH, std::to_string(port), "--heartbeat", "--dead-ms", "50"}, "server port=");
    auto fd = Net::Create(SOCK_DGRAM);
    auto peer = Net::Resolve("localhost", port);
    Net::SendDatagram(fd.Get(), peer, "Heartbeat 1 1000");
    std::this_thread::sleep_for(100ms);
    REQUIRE(server.Text().find("DEAD") != std::string::npos);
    Net::SendDatagram(fd.Get(), peer, "Heartbeat 2 1100");
    std::this_thread::sleep_for(30ms);
    auto text = server.Text();
    REQUIRE(text.find("ALIVE", text.find("DEAD")) != std::string::npos);
}

TEST_CASE("Disk cache survives recreation, rejects private responses and expires", "[proxy]")
{
    TemporaryDirectory directory;
    Http::Response response{200, "OK", {}, std::string("a\0b", 3)};
    DiskCache cache(directory.path, 1);
    cache.Put("key", response, response.Encode());
    REQUIRE(DiskCache(directory.path, 60).Get("key") == response.Encode());
    for (auto name : {"set-cookie", "vary", "content-range"})
    {
        response.headers = {{name, "value"}};
        cache.Put(name, response, response.Encode());
        REQUIRE_FALSE(cache.Get(name));
    }
    for (auto value : {"no-store", "no-cache", "private", "max-age=0"})
    {
        response.headers = {{"cache-control", value}};
        cache.Put(value, response, response.Encode());
        REQUIRE_FALSE(cache.Get(value));
    }
    std::this_thread::sleep_for(1100ms);
    REQUIRE_FALSE(cache.Get("key"));
}

TEST_CASE("Proxy forwards binary HTTP, caches and rejects unsupported requests", "[proxy]")
{
    TemporaryDirectory directory;
    auto listener = Net::Create(SOCK_STREAM);
    Net::Bind(listener.Get(), 0, true);
    REQUIRE(listen(listener.Get(), 8) == 0);
    sockaddr_in address{};
    socklen_t size = sizeof(address);
    REQUIRE(getsockname(listener.Get(), reinterpret_cast<sockaddr*>(&address), &size) == 0);
    int originPort = ntohs(address.sin_port);
    int proxyPort = Port(SOCK_STREAM);
    Process proxy(
        {proxy_server_PATH, std::to_string(proxyPort), "--cache", directory.path.string(), "--timeout-ms", "300"},
        "Proxy http://");
    auto origin = std::async(std::launch::async,
                             [&]
                             {
                                 if (!Net::Wait(listener.Get(), POLLIN, Net::Clock::now() + 3s))
                                 {
                                     return false;
                                 }
                                 Net::Socket client(accept(listener.Get(), nullptr, nullptr));
                                 Net::NonBlocking(client.Get());
                                 std::string request;
                                 Http::ReadHeader(client.Get(), request, Net::Clock::now() + 2s, 400);
                                 Net::SendAll(client.Get(),
                                              "HTTP/1.0 200 OK\r\nContent-Length: 3\r\n\r\n" + std::string("a\0b", 3),
                                              Net::Clock::now() + 2s);
                                 return true;
                             });
    auto fetch = [&](const std::string& method)
    {
        auto deadline = Net::Clock::now() + 2s;
        auto client = Net::Connect("localhost", proxyPort, deadline);
        Net::SendAll(client.Get(),
                     method + " http://127.0.0.1:" + std::to_string(originPort) + "/image HTTP/1.0\r\n\r\n", deadline);
        std::string result;
        while (Http::ReadMore(client.Get(), result, deadline))
        {
        }
        return result;
    };
    auto first = fetch("GET");
    REQUIRE(origin.get());
    REQUIRE(first.ends_with(std::string("a\0b", 3)));
    REQUIRE(fetch("GET") == first);
    REQUIRE(proxy.Text().find("HIT") != std::string::npos);
    REQUIRE(fetch("POST").starts_with("HTTP/1.0 501"));
}

TEST_CASE("Proxy handles chunked, truncated responses, timeout and concurrent clients", "[proxy]")
{
    TemporaryDirectory directory;
    auto listener = Net::Create(SOCK_STREAM);
    Net::Bind(listener.Get(), 0, true);
    REQUIRE(listen(listener.Get(), 16) == 0);
    sockaddr_in address{};
    socklen_t length = sizeof(address);
    REQUIRE(getsockname(listener.Get(), reinterpret_cast<sockaddr*>(&address), &length) == 0);
    int proxyPort = Port(SOCK_STREAM);
    Process proxy(
        {proxy_server_PATH, std::to_string(proxyPort), "--cache", directory.path.string(), "--timeout-ms", "300"},
        "Proxy http://");
    auto fetch = [&](std::string path)
    {
        auto deadline = Net::Clock::now() + 2s;
        auto client = Net::Connect("localhost", proxyPort, deadline);
        Net::SendAll(client.Get(),
                     "GET http://127.0.0.1:" + std::to_string(ntohs(address.sin_port)) + path + " HTTP/1.0\r\n\r\n",
                     deadline);
        std::string result;
        while (Http::ReadMore(client.Get(), result, deadline))
        {
        }
        return result;
    };
    SECTION("chunked")
    {
        auto response = std::async(std::launch::async,
                                   [&]
                                   {
                                       return fetch("/chunked");
                                   });
        REQUIRE(Net::Wait(listener.Get(), POLLIN, Net::Clock::now() + 2s));
        Net::Socket client(accept(listener.Get(), nullptr, nullptr));
        Net::NonBlocking(client.Get());
        std::string request;
        Http::ReadHeader(client.Get(), request, Net::Clock::now() + 2s, 400);
        Net::SendAll(client.Get(), "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n",
                     Net::Clock::now() + 2s);
        REQUIRE(response.get().ends_with("\r\n\r\nabc"));
    }
    SECTION("truncated")
    {
        auto response = std::async(std::launch::async,
                                   [&]
                                   {
                                       return fetch("/truncated");
                                   });
        REQUIRE(Net::Wait(listener.Get(), POLLIN, Net::Clock::now() + 2s));
        {
            Net::Socket client(accept(listener.Get(), nullptr, nullptr));
            Net::NonBlocking(client.Get());
            std::string request;
            Http::ReadHeader(client.Get(), request, Net::Clock::now() + 2s, 400);
            Net::SendAll(client.Get(), "HTTP/1.0 200 OK\r\nContent-Length: 100\r\n\r\nshort", Net::Clock::now() + 2s);
        }
        REQUIRE(response.get().starts_with("HTTP/1.0 502"));
    }
    SECTION("timeout")
    {
        REQUIRE(fetch("/no-response").starts_with("HTTP/1.0 504"));
    }
    SECTION("parallel requests reach origin before any response")
    {
        std::vector<std::future<std::string>> responses;
        for (int i = 0; i < 4; ++i)
        {
            responses.push_back(std::async(std::launch::async,
                                           [&, i]
                                           {
                                               return fetch("/parallel" + std::to_string(i));
                                           }));
        }
        std::vector<Net::Socket> clients;
        for (int i = 0; i < 4; ++i)
        {
            REQUIRE(Net::Wait(listener.Get(), POLLIN, Net::Clock::now() + 2s));
            clients.emplace_back(accept(listener.Get(), nullptr, nullptr));
        }
        for (auto& client : clients)
        {
            Net::NonBlocking(client.Get());
            std::string request;
            Http::ReadHeader(client.Get(), request, Net::Clock::now() + 2s, 400);
            Net::SendAll(client.Get(), "HTTP/1.0 200 OK\r\nContent-Length: 2\r\n\r\nOK", Net::Clock::now() + 2s);
        }
        for (auto& response : responses)
        {
            REQUIRE(response.get().ends_with("\r\n\r\nOK"));
        }
    }
}

TEST_CASE("Received file replaces destination only after commit", "[rdtp]")
{
    TemporaryDirectory directory;
    auto destination = directory.path / "destination";
    Write(destination, "original");
    SECTION("unfinished transfer")
    {
        {
            ReceivedFile file(destination.string());
            file.Open();
            file.Write("partial");
            REQUIRE(Read(destination) == "original");
        }
        REQUIRE(Read(destination) == "original");
    }
    SECTION("completed transfer")
    {
        {
            ReceivedFile file(destination.string());
            file.Open();
            file.Write(std::string("a\0b", 3));
            file.Commit();
        }
        REQUIRE(Read(destination) == std::string("a\0b", 3));
    }
    REQUIRE(std::distance(std::filesystem::directory_iterator(directory.path), std::filesystem::directory_iterator())
            == 1);
}
