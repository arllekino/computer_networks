#include <algorithm>
#include <charconv>
#include <csignal>
#include <iostream>
#include <string>

#include <sys/resource.h>

#include "AsyncServer.h"
#include "Logger.h"
#include "RequestHandler.h"
#include "ServerConfig.h"
#include "ShutdownSignal.h"
#include "ThreadedServer.h"

const rlim_t kDesiredFileLimit = 10240;

int ParseNumber(const std::string& value, const std::string& argument)
{
    int number = 0;
    auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
    if (error != std::errc() || end != value.data() + value.size())
    {
        throw std::invalid_argument("некорректное число для " + argument + ": " + value);
    }
    return number;
}

void PrintUsage(const char* program)
{
    std::cout << "Использование: " << program << " [опции]\n"
              << "\n"
              << "  --port PORT          порт (по умолчанию 8080, должен быть > 1023)\n"
              << "  --root DIR           каталог с файлами сайта (по умолчанию www)\n"
              << "  --mode async|thread  async - мультиплексирование (по умолчанию), thread - поток на подключение\n"
              << "  --idle-timeout SEC   закрывать соединение без активности (по умолчанию 15)\n"
              << "  --quiet              не печатать строку на каждый запрос\n";
}

int main(int argc, char** argv)
{
    std::signal(SIGPIPE, SIG_IGN);

    ServerConfig config;
    std::string mode = "async";
    try
    {
        for (int i = 1; i < argc; ++i)
        {
            std::string argument = argv[i];
            if (argument == "-h" || argument == "--help")
            {
                PrintUsage(argv[0]);
                return 0;
            }
            if (argument == "--quiet")
            {
                Logger::SetVerbose(false);
                continue;
            }
            if (i + 1 >= argc)
            {
                throw std::invalid_argument("не указано значение для " + argument);
            }

            std::string value = argv[++i];
            if (argument == "--port")
            {
                int port = ParseNumber(value, argument);
                if (port <= 1023 || port > 65535)
                {
                    throw std::invalid_argument("порт должен быть в диапазоне 1024..65535");
                }
                config.port = static_cast<uint16_t>(port);
            }
            else if (argument == "--root")
            {
                config.root = value;
            }
            else if (argument == "--mode")
            {
                if (value != "async" && value != "thread")
                {
                    throw std::invalid_argument("--mode принимает async или thread");
                }
                mode = value;
            }
            else if (argument == "--idle-timeout")
            {
                config.idleTimeoutSeconds = std::max(1, ParseNumber(value, argument));
            }
            else
            {
                throw std::invalid_argument("неизвестный аргумент " + argument);
            }
        }
    }
    catch (const std::exception& error)
    {
        std::cerr << "Ошибка: " << error.what() << "\n\n";
        PrintUsage(argv[0]);
        return 2;
    }

    rlimit limit{};
    if (getrlimit(RLIMIT_NOFILE, &limit) == 0)
    {
        limit.rlim_cur = std::min(limit.rlim_max, kDesiredFileLimit);
        setrlimit(RLIMIT_NOFILE, &limit);
    }

    try
    {
        RequestHandler handler(config.root);
        ShutdownSignal signal;
        signal.Install();

        if (mode == "async")
        {
            AsyncServer server(config, handler, signal);
            server.Run();
        }
        else
        {
            ThreadedServer server(config, handler, signal);
            server.Run();
        }
    }
    catch (const std::exception& error)
    {
        Logger::Error(error.what());
        return 1;
    }
    return 0;
}
