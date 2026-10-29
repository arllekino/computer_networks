#ifndef COMMON_H
#define COMMON_H

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

#define MESSAGE_MAX_LENGTH 1024
#define PEER_ADDRESS_LENGTH 64

typedef struct
{
    char name[MESSAGE_MAX_LENGTH];
    int number;
} Message;

typedef enum
{
    READ_LINE_OK,
    READ_LINE_AGAIN,
    READ_LINE_CLOSED,
    READ_LINE_TOO_LONG,
    READ_LINE_ERROR,
} ReadLineResult;

typedef struct
{
    char data[MESSAGE_MAX_LENGTH];
    size_t length;
} LineBuffer;

static void LogInfo(const char* format, ...) __attribute__((format(printf, 1, 2)));
static void LogError(const char* format, ...) __attribute__((format(printf, 1, 2)));

static pthread_mutex_t g_logMutex = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local char g_threadName[32] = "main";

static int EncodeMessage(const Message* message, char* buffer, size_t size)
{
    int length = snprintf(buffer, size, "%d %s\n", message->number, message->name);
    if (length < 0 || (size_t)length >= size)
    {
        return -1;
    }
    return length;
}

static bool DecodeMessage(const char* line, Message* message)
{
    char* end = NULL;
    errno = 0;
    long number = strtol(line, &end, 10);
    if (end == line || *end != ' ' || end[1] == '\0' || errno == ERANGE || number < INT_MIN || number > INT_MAX)
    {
        return false;
    }

    message->number = (int)number;
    snprintf(message->name, sizeof(message->name), "%s", end + 1);
    return true;
}

static int SendAll(int fd, const char* data, size_t length)
{
    size_t sent = 0;
    while (sent < length)
    {
        ssize_t written = send(fd, data + sent, length - sent, 0);
        if (written < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return -1;
        }
        sent += (size_t)written;
    }
    return 0;
}

static ReadLineResult ReadLine(int fd, LineBuffer* buffer, char* line, size_t lineSize)
{
    while (true)
    {
        char* newline = memchr(buffer->data, '\n', buffer->length);
        if (newline != NULL)
        {
            size_t lineLength = (size_t)(newline - buffer->data);
            size_t consumed = lineLength + 1;
            if (lineLength > 0 && buffer->data[lineLength - 1] == '\r')
            {
                --lineLength;
            }
            if (lineLength >= lineSize)
            {
                return READ_LINE_TOO_LONG;
            }

            memcpy(line, buffer->data, lineLength);
            line[lineLength] = '\0';
            memmove(buffer->data, buffer->data + consumed, buffer->length - consumed);
            buffer->length -= consumed;
            return READ_LINE_OK;
        }

        if (buffer->length == sizeof(buffer->data))
        {
            return READ_LINE_TOO_LONG;
        }

        ssize_t received = recv(fd, buffer->data + buffer->length, sizeof(buffer->data) - buffer->length, 0);
        if (received > 0)
        {
            buffer->length += (size_t)received;
            continue;
        }
        if (received == 0)
        {
            return READ_LINE_CLOSED;
        }
        if (errno == EINTR)
        {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            return READ_LINE_AGAIN;
        }
        return READ_LINE_ERROR;
    }
}

static const char* DescribeReadLineResult(ReadLineResult result)
{
    switch (result)
    {
    case READ_LINE_OK:
        return "строка получена";
    case READ_LINE_AGAIN:
        return "таймаут ожидания данных";
    case READ_LINE_CLOSED:
        return "соединение закрыто собеседником";
    case READ_LINE_TOO_LONG:
        return "сообщение превышает допустимую длину";
    case READ_LINE_ERROR:
        return strerror(errno);
    }
    return "неизвестная ошибка";
}

static void WriteLog(FILE* stream, const char* prefix, const char* format, va_list arguments)
{
    char message[4096];
    vsnprintf(message, sizeof(message), format, arguments);

    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    struct tm local;
    localtime_r(&now.tv_sec, &local);
    char time[16];
    strftime(time, sizeof(time), "%H:%M:%S", &local);

    pthread_mutex_lock(&g_logMutex);
    fprintf(stream, "%s.%03ld [%s] %s%s\n", time, now.tv_nsec / 1000000, g_threadName, prefix, message);
    fflush(stream);
    pthread_mutex_unlock(&g_logMutex);
}

static void LogInfo(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    WriteLog(stdout, "", format, arguments);
    va_end(arguments);
}

static void LogError(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    WriteLog(stderr, "ОШИБКА: ", format, arguments);
    va_end(arguments);
}

#endif
