#include <csignal>

#include "Application.h"

int main(int argc, char** argv)
{
    std::signal(SIGPIPE, SIG_IGN);

    Application application;
    return application.Run(argc, argv);
}
