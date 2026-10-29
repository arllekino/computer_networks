#include <getopt.h>
#include <limits.h>
#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "common.h"

#define MIN_NUMBER 1
#define MAX_NUMBER 100
#define TIMEOUT_SECONDS 10

typedef struct
{
    const char* name;
    const char* host;
    const char* port;
} ClientConfig;

static int ReadNumber(int* number)
{
    while (true)
    {
        printf("Введите целое число от %d до %d: ", MIN_NUMBER, MAX_NUMBER);
        fflush(stdout);

        char input[128];
        if (fgets(input, sizeof(input), stdin) == NULL)
        {
            LogError("ввод закрыт, число не получено");
            return -1;
        }
        if (!isatty(STDIN_FILENO))
        {
            printf("%s", input);
        }

        char* end = NULL;
        errno = 0;
        long parsed = strtol(input, &end, 10);
        while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')
        {
            ++end;
        }
        if (end == input || *end != '\0' || errno == ERANGE || parsed < INT_MIN || parsed > INT_MAX)
        {
            printf("Это не целое число, попробуйте ещё раз\n");
            continue;
        }

        *number = (int)parsed;
        if (*number < MIN_NUMBER || *number > MAX_NUMBER)
        {
            LogInfo("Число %d вне диапазона - сервер завершит работу", *number);
        }
        return 0;
    }
}

static int ConnectToServer(int fd, const ClientConfig* config)
{
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
    struct addrinfo* addresses = NULL;
    int status = getaddrinfo(config->host, config->port, &hints, &addresses);
    if (status != 0)
    {
        LogError("getaddrinfo %s: %s", config->host, gai_strerror(status));
        return -1;
    }

    int result = connect(fd, addresses->ai_addr, addresses->ai_addrlen);
    if (result < 0)
    {
        LogError("connect %s:%s: %s", config->host, config->port, strerror(errno));
    }
    freeaddrinfo(addresses);
    return result;
}

static int SendAndReceive(int fd, const ClientConfig* config, int number, Message* reply)
{
    struct timeval timeout = {.tv_sec = TIMEOUT_SECONDS, .tv_usec = 0};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0
        || setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0)
    {
        LogError("setsockopt: %s", strerror(errno));
        return -1;
    }

    LogInfo("Подключение к %s:%s...", config->host, config->port);
    if (ConnectToServer(fd, config) < 0)
    {
        return -1;
    }
    LogInfo("Подключено");

    Message request = {.number = number};
    snprintf(request.name, sizeof(request.name), "%s", config->name);
    char buffer[MESSAGE_MAX_LENGTH + 16];
    int length = EncodeMessage(&request, buffer, sizeof(buffer));
    if (length < 0)
    {
        LogError("имя клиента слишком длинное");
        return -1;
    }
    if (SendAll(fd, buffer, (size_t)length) < 0)
    {
        LogError("send: %s", strerror(errno));
        return -1;
    }
    LogInfo("Отправлено %d байт: имя \"%s\", число %d", length, config->name, number);

    LogInfo("Ожидание ответа сервера...");
    LineBuffer lineBuffer = {.length = 0};
    char line[MESSAGE_MAX_LENGTH];
    ReadLineResult result = ReadLine(fd, &lineBuffer, line, sizeof(line));
    if (result != READ_LINE_OK)
    {
        LogError("recv: %s", DescribeReadLineResult(result));
        return -1;
    }
    if (!DecodeMessage(line, reply))
    {
        LogError("некорректный ответ сервера: \"%s\"", line);
        return -1;
    }
    LogInfo("Получено %zu байт", strlen(line) + 1);
    return 0;
}

static int Exchange(const ClientConfig* config, int number, Message* reply)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        LogError("socket: %s", strerror(errno));
        return -1;
    }
    LogInfo("Сокет создан (fd %d)", fd);

    int status = SendAndReceive(fd, config, number, reply);
    close(fd);
    LogInfo("Сокет закрыт");
    return status;
}

static void PrintResult(const ClientConfig* config, int number, const Message* reply)
{
    printf("\n"
           "Имя клиента:   %s\n"
           "Имя сервера:   %s\n"
           "Число клиента: %d\n"
           "Число сервера: %d\n"
           "Сумма:         %lld\n",
           config->name, reply->name, number, reply->number, (long long)number + reply->number);
}

static void PrintUsage(const char* program)
{
    printf("Использование: %s [опции]\n"
           "\n"
           "  -H, --host HOST   адрес сервера (по умолчанию 127.0.0.1)\n"
           "  -p, --port PORT   порт сервера (по умолчанию 5555)\n"
           "  -n, --name NAME   имя клиента (по умолчанию \"Common Client\")\n",
           program);
}

int main(int argc, char** argv)
{
    signal(SIGPIPE, SIG_IGN);

    ClientConfig config = {.name = "Common Client", .host = "127.0.0.1", .port = "5555"};
    static const struct option options[] = {
        {"host", required_argument, NULL, 'H'},
        {"port", required_argument, NULL, 'p'},
        {"name", required_argument, NULL, 'n'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };

    int option;
    while ((option = getopt_long(argc, argv, "H:p:n:h", options, NULL)) != -1)
    {
        switch (option)
        {
        case 'H':
            config.host = optarg;
            break;
        case 'p':
        {
            char* end = NULL;
            errno = 0;
            long port = strtol(optarg, &end, 10);
            if (end == optarg || *end != '\0' || errno == ERANGE || port < 1 || port > 65535)
            {
                fprintf(stderr, "Ошибка: порт должен быть в диапазоне 1..65535\n");
                return 2;
            }
            config.port = optarg;
            break;
        }
        case 'n':
            config.name = optarg;
            break;
        case 'h':
            PrintUsage(argv[0]);
            return 0;
        default:
            PrintUsage(argv[0]);
            return 2;
        }
    }

    int number;
    Message reply;
    if (ReadNumber(&number) < 0 || Exchange(&config, number, &reply) < 0)
    {
        return 1;
    }
    PrintResult(&config, number, &reply);
    return 0;
}
