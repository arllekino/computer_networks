#include "Ping.h"

int main(int argc, char** argv)
{
    Net::InstallSignals();
    try
    {
        if (argc < 3)
        {
            throw std::runtime_error("Использование: udp_pinger_client host port [--count N] [--timeout-ms N] "
                                     "[--interval-ms N] [--heartbeat]");
        }
        PingConfig config;
        config.Parse(argc, argv, 3);
        auto pingClient = PingClient();
        pingClient.Run(Net::Resolve(argv[1], Net::Number(argv[2], 1, 65535)), config);
        return Net::stopped ? 1 : 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Ошибка: " << error.what() << '\n';
        return 1;
    }
}
