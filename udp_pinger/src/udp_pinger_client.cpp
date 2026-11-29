#include "Network.h"
#include "PingClient.h"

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
        PingClient pingClient;
        pingClient.Run(Net::Resolve(argv[1], Net::Number(argv[2], 1, Net::kMaxPort)), config);
        return Net::stopped ? 1 : 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Ошибка: " << error.what() << '\n';
        return 1;
    }
}
