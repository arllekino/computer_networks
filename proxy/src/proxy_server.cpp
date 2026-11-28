#include "ProxyServer.h"

int main(int argc, char** argv)
{
    Net::InstallSignals();
    try
    {
        ProxyConfig config;
        config.Parse(argc, argv);
        ProxyServer(std::move(config)).Run();
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Ошибка: " << error.what() << '\n';
        return 1;
    }
}
