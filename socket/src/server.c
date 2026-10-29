#include <arpa/inet.h>
#include <errno.h>
#include <getopt.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "common.h"

#define MIN_NUMBER 1
#define MAX_NUMBER 100

typedef struct
{
    uint16_t port;
    const char* name;
    int number;
} ServerConfig;

typedef struct
{
    const ServerConfig* config;
    int listenFd;
    int stopReadFd;
    int stopWriteFd;
    atomic_bool isStopping;
    atomic_ulong clientCount;
} Server;

typedef struct
{
    Server* server;
    int fd;
    unsigned long index;
    char peer[PEER_ADDRESS_LENGTH];
} Client;

static void RequestStop(Server* server)
{
    if (atomic_exchange(&server->isStopping, true))
    {
        return;
    }
    char byte = 1;
    ssize_t ignored = write(server->stopWriteFd, &byte, 1);
    (void)ignored;
}

static void* ServeClient(void* argument)
{
    Client* client = argument;
    const ServerConfig* config = client->server->config;
    snprintf(g_threadName, sizeof(g_threadName), "client-%lu", client->index);

    bool shouldStop = false;
    LineBuffer lineBuffer = {.length = 0};
    char line[MESSAGE_MAX_LENGTH];
    Message request;
    ReadLineResult result = ReadLine(client->fd, &lineBuffer, line, sizeof(line));
    if (result != READ_LINE_OK)
    {
        LogError("%s: %s", client->peer, DescribeReadLineResult(result));
    }
    else if (!DecodeMessage(line, &request))
    {
        LogError("%s: ожидалось сообщение \"<число> <имя>\", получено \"%s\"", client->peer, line);
    }
    else
    {
        LogInfo("Получено %zu байт от %s", strlen(line) + 1, client->peer);
        LogInfo("Запрос от %s\n"
                "    Имя клиента:   %s\n"
                "    Имя сервера:   %s\n"
                "    Число клиента: %d\n"
                "    Число сервера: %d\n"
                "    Сумма:         %lld",
                client->peer, request.name, config->name, request.number, config->number,
                (long long)request.number + config->number);

        Message reply = {.number = config->number};
        snprintf(reply.name, sizeof(reply.name), "%s", config->name);
        char buffer[MESSAGE_MAX_LENGTH + 16];
        int length = EncodeMessage(&reply, buffer, sizeof(buffer));
        if (length > 0 && SendAll(client->fd, buffer, (size_t)length) == 0)
        {
            LogInfo("Ответ отправлен %s (%d байт)", client->peer, length);
        }
        else
        {
            LogError("не удалось ответить %s: %s", client->peer, strerror(errno));
        }

        if (request.number < MIN_NUMBER || request.number > MAX_NUMBER)
        {
            LogInfo("Клиент %s прислал число %d вне диапазона %d..%d, сервер завершает работу", client->peer,
                    request.number, MIN_NUMBER, MAX_NUMBER);
            shouldStop = true;
        }
    }

    close(client->fd);
    LogInfo("Соединение с %s закрыто", client->peer);
    if (shouldStop)
    {
        RequestStop(client->server);
    }
    free(client);
    return NULL;
}

static int CreateListeningSocket(Server* server)
{
    server->listenFd = socket(AF_INET, SOCK_STREAM, 0);
    if (server->listenFd < 0)
    {
        LogError("socket: %s", strerror(errno));
        return -1;
    }
    LogInfo("Слушающий сокет создан (fd %d)", server->listenFd);

    int enable = 1;
    setsockopt(server->listenFd, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));

    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_ANY),
        .sin_port = htons(server->config->port),
    };
    if (bind(server->listenFd, (struct sockaddr*)&address, sizeof(address)) < 0)
    {
        LogError("bind на порт %u: %s", server->config->port, strerror(errno));
        return -1;
    }
    LogInfo("Сокет привязан к порту %u", server->config->port);

    if (listen(server->listenFd, SOMAXCONN) < 0)
    {
        LogError("listen: %s", strerror(errno));
        return -1;
    }
    LogInfo("Ожидание подключений (listen, backlog %d)", SOMAXCONN);
    return 0;
}

static void AcceptClient(Server* server)
{
    struct sockaddr_in address;
    socklen_t addressLength = sizeof(address);
    int fd = accept(server->listenFd, (struct sockaddr*)&address, &addressLength);
    if (fd < 0)
    {
        if (errno != EINTR && errno != ECONNABORTED)
        {
            LogError("accept: %s", strerror(errno));
        }
        return;
    }

    Client* client = malloc(sizeof(*client));
    if (client == NULL)
    {
        LogError("нет памяти для клиента");
        close(fd);
        return;
    }
    client->server = server;
    client->fd = fd;
    client->index = atomic_fetch_add(&server->clientCount, 1) + 1;
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &address.sin_addr, ip, sizeof(ip));
    snprintf(client->peer, sizeof(client->peer), "%s:%u", ip, ntohs(address.sin_port));
    LogInfo("Принято подключение от %s (fd %d)", client->peer, fd);

    pthread_t thread;
    if (pthread_create(&thread, NULL, ServeClient, client) != 0)
    {
        LogError("не удалось создать поток для %s", client->peer);
        close(fd);
        free(client);
        return;
    }
    pthread_detach(thread);
}

static int RunServer(const ServerConfig* config)
{
    Server server = {.config = config, .listenFd = -1, .stopReadFd = -1, .stopWriteFd = -1};
    int fds[2];
    if (pipe(fds) < 0)
    {
        LogError("pipe: %s", strerror(errno));
        return -1;
    }
    server.stopReadFd = fds[0];
    server.stopWriteFd = fds[1];

    int status = CreateListeningSocket(&server);
    if (status == 0)
    {
        LogInfo("Сервер \"%s\" запущен, на каждого клиента создается отдельный поток. Ctrl+C - остановка",
                config->name);
        struct pollfd watched[] = {
            {.fd = server.listenFd, .events = POLLIN},
            {.fd = server.stopReadFd, .events = POLLIN},
        };
        while (!atomic_load(&server.isStopping))
        {
            if (poll(watched, 2, -1) < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                LogError("poll: %s", strerror(errno));
                status = -1;
                break;
            }
            if (watched[0].revents & POLLIN)
            {
                AcceptClient(&server);
            }
        }
        LogInfo("Сервер остановлен, обслужено клиентов: %lu", atomic_load(&server.clientCount));
    }

    if (server.listenFd >= 0)
    {
        close(server.listenFd);
    }
    close(server.stopReadFd);
    close(server.stopWriteFd);
    return status;
}

static void PrintUsage(const char* program)
{
    printf("Использование: %s [опции]\n"
           "\n"
           "  -p, --port PORT      порт (по умолчанию 5555, должен быть > 1023)\n"
           "  -n, --name NAME      имя сервера (по умолчанию \"My server\")\n"
           "  -N, --number N       число сервера (по умолчанию 50)\n",
           program);
}

static bool ParseInt(const char* text, long min, long max, int* value)
{
    char* end = NULL;
    errno = 0;
    long parsed = strtol(text, &end, 10);
    if (end == text || *end != '\0' || errno == ERANGE || parsed < min || parsed > max)
    {
        return false;
    }
    *value = (int)parsed;
    return true;
}

static int ParseArguments(int argc, char** argv, ServerConfig* config)
{
    static const struct option options[] = {
        {"port", required_argument, NULL, 'p'},
        {"name", required_argument, NULL, 'n'},
        {"number", required_argument, NULL, 'N'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };

    int option;
    int value;
    while ((option = getopt_long(argc, argv, "p:n:N:h", options, NULL)) != -1)
    {
        switch (option)
        {
        case 'p':
            if (!ParseInt(optarg, 1024, 65535, &value))
            {
                fprintf(stderr, "Ошибка: порт должен быть в диапазоне 1024..65535\n");
                return -1;
            }
            config->port = (uint16_t)value;
            break;
        case 'n':
            config->name = optarg;
            break;
        case 'N':
            if (!ParseInt(optarg, INT32_MIN, INT32_MAX, &config->number))
            {
                fprintf(stderr, "Ошибка: некорректное число сервера\n");
                return -1;
            }
            break;
        case 'h':
            PrintUsage(argv[0]);
            exit(EXIT_SUCCESS);
        default:
            PrintUsage(argv[0]);
            return -1;
        }
    }
    return 0;
}

int main(int argc, char** argv)
{
    signal(SIGPIPE, SIG_IGN);

    ServerConfig config = {
        .port = 5555,
        .name = "My server",
        .number = 50,
    };
    if (ParseArguments(argc, argv, &config) < 0)
    {
        return 2;
    }
    return RunServer(&config) == 0 ? 0 : 1;
}
