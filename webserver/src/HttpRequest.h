#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <map>
#include <sstream>
#include <string>

struct HttpRequest
{
    std::string method;
    std::string target;
    std::string path;
    std::string version;
    std::map<std::string, std::string> headers;
    bool keepAlive = false;

    std::string GetRequestLine() const
    {
        return method + " " + target + " " + version;
    }
};

class HttpParser
{
public:
    enum class Result
    {
        Incomplete,
        Complete,
        Invalid,
        TooLarge,
    };

    static constexpr size_t kMaxHeaderSize = 8192;

    static Result Parse(std::string& buffer, HttpRequest& request)
    {
        size_t headerEnd = buffer.find("\r\n\r\n");
        size_t separatorLength = 4;
        if (headerEnd == std::string::npos)
        {
            headerEnd = buffer.find("\n\n");
            separatorLength = 2;
        }
        if (headerEnd == std::string::npos)
        {
            return buffer.size() > kMaxHeaderSize ? Result::TooLarge : Result::Incomplete;
        }
        if (headerEnd > kMaxHeaderSize)
        {
            return Result::TooLarge;
        }

        std::istringstream stream(buffer.substr(0, headerEnd));
        buffer.erase(0, headerEnd + separatorLength);
        request = HttpRequest();

        std::string line;
        std::getline(stream, line);
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        if (!ParseRequestLine(line, request))
        {
            return Result::Invalid;
        }

        while (std::getline(stream, line))
        {
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }
            size_t colon = line.find(':');
            if (colon == std::string::npos || colon == 0)
            {
                return Result::Invalid;
            }
            request.headers[ToLower(line.substr(0, colon))] = Trim(line.substr(colon + 1));
        }

        std::string connection = ToLower(request.headers.count("connection") ? request.headers["connection"] : "");
        request.keepAlive = request.version == "HTTP/1.1" ? connection != "close" : connection == "keep-alive";

        if (request.headers.count("content-length") && request.headers["content-length"] != "0")
        {
            request.keepAlive = false;
        }
        if (request.headers.count("transfer-encoding"))
        {
            request.keepAlive = false;
        }
        return Result::Complete;
    }

private:
    static bool ParseRequestLine(const std::string& line, HttpRequest& request)
    {
        std::istringstream stream(line);
        std::string extra;
        if (!(stream >> request.method >> request.target >> request.version) || (stream >> extra))
        {
            return false;
        }
        if (request.version != "HTTP/1.0" && request.version != "HTTP/1.1")
        {
            return false;
        }
        if (request.target.empty() || request.target[0] != '/')
        {
            return false;
        }
        return DecodePath(request.target, request.path);
    }

    static bool DecodePath(const std::string& target, std::string& path)
    {
        std::string raw = target.substr(0, target.find_first_of("?#"));
        path.clear();
        for (size_t i = 0; i < raw.size(); ++i)
        {
            if (raw[i] != '%')
            {
                path += raw[i];
                continue;
            }
            if (i + 2 >= raw.size() || !std::isxdigit(static_cast<unsigned char>(raw[i + 1]))
                || !std::isxdigit(static_cast<unsigned char>(raw[i + 2])))
            {
                return false;
            }
            path += static_cast<char>(std::stoi(raw.substr(i + 1, 2), nullptr, 16));
            i += 2;
        }
        return path.find('\0') == std::string::npos;
    }

    static std::string ToLower(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c)
        {
            return static_cast<char>(std::tolower(c));
        });
        return text;
    }

    static std::string Trim(const std::string& text)
    {
        size_t begin = text.find_first_not_of(" \t");
        if (begin == std::string::npos)
        {
            return "";
        }
        size_t end = text.find_last_not_of(" \t");
        return text.substr(begin, end - begin + 1);
    }
};
