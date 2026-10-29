#pragma once

#include <cstdint>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

#include "FileDescriptor.h"

struct HttpResponse
{
    int status = 200;
    std::string contentType = "text/plain; charset=utf-8";
    std::string body;
    FileDescriptor file;
    uint64_t contentLength = 0;
    bool keepAlive = false;
    bool isHead = false;
    std::vector<std::pair<std::string, std::string>> extraHeaders;

    std::string BuildHeader() const
    {
        std::string header = "HTTP/1.1 " + std::to_string(status) + " " + GetReasonPhrase(status) + "\r\n";
        header += "Server: computer-networks-webserver\r\n";
        header += "Date: " + FormatHttpDate() + "\r\n";
        header += "Content-Type: " + contentType + "\r\n";
        header += "Content-Length: " + std::to_string(contentLength) + "\r\n";
        header += std::string("Connection: ") + (keepAlive ? "keep-alive" : "close") + "\r\n";
        for (const auto& extraHeader : extraHeaders)
        {
            header += extraHeader.first + ": " + extraHeader.second + "\r\n";
        }
        header += "\r\n";
        return header;
    }

    uint64_t GetBodyBytesToSend() const
    {
        return isHead ? 0 : contentLength;
    }

    static HttpResponse MakeError(int status, bool keepAlive)
    {
        HttpResponse response;
        response.status = status;
        response.keepAlive = keepAlive;
        response.body = status == 404 ? "File Not Found" : std::string(GetReasonPhrase(status));
        response.body += "\n";
        response.contentLength = response.body.size();
        return response;
    }

    static const char* GetReasonPhrase(int status)
    {
        switch (status)
        {
        case 200:
            return "OK";
        case 400:
            return "Bad Request";
        case 403:
            return "Forbidden";
        case 404:
            return "Not Found";
        case 405:
            return "Method Not Allowed";
        case 431:
            return "Request Header Fields Too Large";
        case 500:
            return "Internal Server Error";
        case 503:
            return "Service Unavailable";
        default:
            return "Unknown";
        }
    }

private:
    static std::string FormatHttpDate()
    {
        std::time_t now = std::time(nullptr);
        std::tm utc{};
        gmtime_r(&now, &utc);
        char buffer[64];
        std::strftime(buffer, sizeof(buffer), "%a, %d %b %Y %H:%M:%S GMT", &utc);
        return buffer;
    }
};
