#pragma once

#include <cerrno>
#include <csignal>
#include <cstring>
#include <stdexcept>
#include <string>

#include <fcntl.h>
#include <unistd.h>

class ShutdownSignal
{
public:
    ShutdownSignal()
    {
        int fds[2];
        if (pipe(fds) < 0)
        {
            throw std::runtime_error(std::string("pipe: ") + std::strerror(errno));
        }
        m_readFd = fds[0];
        m_writeFd = fds[1];
        fcntl(m_readFd, F_SETFL, fcntl(m_readFd, F_GETFL) | O_NONBLOCK);
        fcntl(m_writeFd, F_SETFL, fcntl(m_writeFd, F_GETFL) | O_NONBLOCK);
    }

    ~ShutdownSignal()
    {
        m_signalWriteFd = -1;
        close(m_readFd);
        close(m_writeFd);
    }

    ShutdownSignal(const ShutdownSignal&) = delete;
    ShutdownSignal& operator=(const ShutdownSignal&) = delete;

    void Install()
    {
        m_signalWriteFd = m_writeFd;

        struct sigaction action{};
        action.sa_handler = &ShutdownSignal::HandleSignal;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_RESTART;
        sigaction(SIGINT, &action, nullptr);
        sigaction(SIGTERM, &action, nullptr);
    }

    int Consume()
    {
        int count = 0;
        char buffer[16];
        ssize_t received;
        while ((received = read(m_readFd, buffer, sizeof(buffer))) > 0)
        {
            count += static_cast<int>(received);
        }
        return count;
    }

    int GetReadFd() const
    {
        return m_readFd;
    }

private:
    static void HandleSignal(int)
    {
        int savedErrno = errno;
        if (m_signalWriteFd >= 0)
        {
            char byte = 1;
            ssize_t ignored = write(m_signalWriteFd, &byte, 1);
            (void)ignored;
        }
        errno = savedErrno;
    }

    int m_readFd;
    int m_writeFd;

    static inline volatile sig_atomic_t m_signalWriteFd = -1;
};
