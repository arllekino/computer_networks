#include "Ping.h"

int main(int argc, char** argv)
{
    Net::InstallSignals();
    try
    {
        if (argc < 2)
        {
            throw std::runtime_error("Использование: udp_pinger_server port [--loss %] [--seed N] [--delay-ms N] "
                                     "[--heartbeat] [--dead-ms N]");
        }
        PingConfig config;
        config.Parse(argc, argv, 2);
        auto pingServer = PingServer();
        pingServer.Run(Net::Number(argv[1], 1, 65535), config);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Ошибка: " << error.what() << '\n';
        return 1;
    }
}
