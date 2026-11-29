#include "Receiver.h"

int main(int argc, char** argv)
{
    Net::InstallSignals();
    try
    {
        if (argc < 3)
        {
            throw std::runtime_error("Использование: rdt_receiver port file [-d] [--loss %] [--delay-ms N] [--corrupt "
                                     "%] [--seed N] [--idle-ms N] [--linger-ms N]");
        }
        RdtConfig config;
        config.Parse(argc, argv, 3);
        Receiver(config, Net::Number(argv[1], 1, Net::kMaxPort)).Run(argv[2]);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Ошибка: " << error.what() << '\n';
        return 1;
    }
}
