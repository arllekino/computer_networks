#include "Sender.h"

int main(int argc, char** argv)
{
    Net::InstallSignals();
    try
    {
        if (argc < 4)
        {
            throw std::runtime_error("Использование: rdt_sender host port file [-d] [--window N] [--loss %] "
                                     "[--delay-ms N] [--corrupt %] [--seed N] [--timeout-ms N] [--retries N]");
        }
        RdtConfig config;
        config.Parse(argc, argv, 4);
        Sender(config, Net::Resolve(argv[1], Net::Number(argv[2], 1, Net::kMaxPort))).Run(argv[3]);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Ошибка: " << error.what() << '\n';
        return 1;
    }
}
