#pragma once

#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include <unistd.h>

#if defined(__linux__)
#include <sys/epoll.h>
#else
#include <sys/event.h>
#include <sys/time.h>
#endif

class Poller
{
public:
    struct Event
    {
        int fd;
        bool isReadable;
        bool isWritable;
    };

    ~Poller()
    {
        close(m_fd);
    }

    Poller(const Poller&) = delete;
    Poller& operator=(const Poller&) = delete;

#if defined(__linux__)

    Poller()
        : m_fd(epoll_create1(EPOLL_CLOEXEC))
    {
        if (m_fd < 0)
        {
            throw MakeError("epoll_create1");
        }
    }

    void Watch(int fd, bool isReadInterested, bool isWriteInterested)
    {
        epoll_event event{};
        event.events = (isReadInterested ? EPOLLIN : 0) | (isWriteInterested ? EPOLLOUT : 0);
        event.data.fd = fd;
        if (epoll_ctl(m_fd, EPOLL_CTL_MOD, fd, &event) == 0)
        {
            return;
        }
        if (errno != ENOENT || epoll_ctl(m_fd, EPOLL_CTL_ADD, fd, &event) < 0)
        {
            throw MakeError("epoll_ctl");
        }
    }

    void Remove(int fd)
    {
        epoll_ctl(m_fd, EPOLL_CTL_DEL, fd, nullptr);
    }

    std::vector<Event> Wait(int timeoutMs)
    {
        epoll_event events[kMaxEvents];
        int count = epoll_wait(m_fd, events, kMaxEvents, timeoutMs);
        if (count < 0)
        {
            if (errno == EINTR)
            {
                return {};
            }
            throw MakeError("epoll_wait");
        }

        std::vector<Event> result;
        for (int i = 0; i < count; ++i)
        {
            bool isBroken = (events[i].events & (EPOLLERR | EPOLLHUP)) != 0;
            result.push_back({events[i].data.fd, (events[i].events & EPOLLIN) != 0 || isBroken,
                              (events[i].events & EPOLLOUT) != 0});
        }
        return result;
    }

    static const char* GetBackendName()
    {
        return "epoll";
    }

#else

    Poller()
        : m_fd(kqueue())
    {
        if (m_fd < 0)
        {
            throw MakeError("kqueue");
        }
    }

    void Watch(int fd, bool isReadInterested, bool isWriteInterested)
    {
        struct kevent changes[2];
        EV_SET(&changes[0], fd, EVFILT_READ, (isReadInterested ? EV_ADD : EV_DELETE) | EV_RECEIPT, 0, 0, nullptr);
        EV_SET(&changes[1], fd, EVFILT_WRITE, (isWriteInterested ? EV_ADD : EV_DELETE) | EV_RECEIPT, 0, 0, nullptr);

        struct kevent receipts[2];
        int count = kevent(m_fd, changes, 2, receipts, 2, nullptr);
        if (count < 0)
        {
            throw MakeError("kevent");
        }
        for (int i = 0; i < count; ++i)
        {
            if ((receipts[i].flags & EV_ERROR) && receipts[i].data != 0 && receipts[i].data != ENOENT)
            {
                errno = static_cast<int>(receipts[i].data);
                throw MakeError("kevent");
            }
        }
    }

    void Remove(int fd)
    {
        Watch(fd, false, false);
    }

    std::vector<Event> Wait(int timeoutMs)
    {
        timespec timeout{};
        timeout.tv_sec = timeoutMs / 1000;
        timeout.tv_nsec = static_cast<long>(timeoutMs % 1000) * 1000000;

        struct kevent events[kMaxEvents];
        int count = kevent(m_fd, nullptr, 0, events, kMaxEvents, timeoutMs < 0 ? nullptr : &timeout);
        if (count < 0)
        {
            if (errno == EINTR)
            {
                return {};
            }
            throw MakeError("kevent");
        }

        std::vector<Event> result;
        for (int i = 0; i < count; ++i)
        {
            int fd = static_cast<int>(events[i].ident);
            bool isRead = events[i].filter == EVFILT_READ;
            result.push_back({fd, isRead || (events[i].flags & EV_EOF) != 0, events[i].filter == EVFILT_WRITE});
        }
        return result;
    }

    static const char* GetBackendName()
    {
        return "kqueue";
    }

#endif

private:
    static std::runtime_error MakeError(const std::string& operation)
    {
        return std::runtime_error(operation + ": " + std::strerror(errno));
    }

    static constexpr int kMaxEvents = 256;

    int m_fd;
};
