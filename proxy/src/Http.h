#pragma once

#include <cctype>
#include <map>
#include <set>
#include <sstream>
#include <vector>

#include "Network.h"

class HttpError : public std::runtime_error
{
public:
    HttpError(int status, const std::string& message)
        : std::runtime_error(message)
        , status(status)
    {
    }
    int status;
};

namespace Http
{
constexpr size_t kMaxHeader = 32768;
constexpr size_t kMaxObject = 64 * 1024 * 1024;
using Headers = std::map<std::string, std::string>;

inline std::string Lower(std::string text)
{
    for (char& ch : text)
    {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

inline std::string Trim(const std::string& text)
{
    size_t begin = text.find_first_not_of(" \t");
    if (begin == std::string::npos)
    {
        return {};
    }
    return text.substr(begin, text.find_last_not_of(" \t") - begin + 1);
}

inline bool Token(const std::string& text)
{
    return !text.empty()
           && text.find_first_not_of("!#$%&'*+-.^_`|~0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ")
                  == std::string::npos;
}

inline std::vector<std::string> Split(const std::string& text, char delimiter)
{
    std::vector<std::string> values;
    std::istringstream stream(text);
    std::string value;
    while (std::getline(stream, value, delimiter))
    {
        values.push_back(Trim(value));
    }
    return values;
}

inline Headers ParseHeaders(std::istringstream& stream, int error)
{
    Headers headers;
    std::string line;
    while (std::getline(stream, line))
    {
        if (line.empty() || line.back() != '\r')
        {
            throw HttpError(error, "Ожидался CRLF");
        }
        line.pop_back();
        size_t colon = line.find(':');
        if (colon == std::string::npos || !Token(line.substr(0, colon)))
        {
            throw HttpError(error, "Некорректный заголовок");
        }
        std::string name = Lower(line.substr(0, colon));
        std::string value = Trim(line.substr(colon + 1));
        for (unsigned char ch : value)
        {
            if ((ch < 32 && ch != '\t') || ch == 127)
            {
                throw HttpError(error, "Управляющий символ в заголовке");
            }
        }
        if (headers.count(name))
        {
            throw HttpError(error, "Повторный заголовок: " + name);
        }
        headers[name] = value;
    }
    return headers;
}

inline std::set<std::string> HopHeaders(const Headers& headers)
{
    std::set<std::string> names
        = {"connection", "proxy-connection",    "keep-alive",        "te", "trailer", "transfer-encoding",
           "upgrade",    "proxy-authorization", "proxy-authenticate"};
    if (headers.count("connection"))
    {
        for (const auto& name : Split(Lower(headers.at("connection")), ','))
        {
            names.insert(name);
        }
    }
    return names;
}

inline bool ReadMore(int fd, std::string& buffer, Net::Clock::time_point deadline)
{
    while (true)
    {
        if (!Net::Wait(fd, POLLIN, deadline))
        {
            throw HttpError(504, "Тайм-аут чтения");
        }
        char bytes[16384];
        ssize_t count = recv(fd, bytes, sizeof(bytes), 0);
        if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
        {
            continue;
        }
        if (count < 0)
        {
            throw Net::Error("recv");
        }
        if (!count)
        {
            return false;
        }
        buffer.append(bytes, static_cast<size_t>(count));
        if (buffer.size() > kMaxObject + kMaxHeader)
        {
            throw HttpError(502, "Объект превышает 64 MiB");
        }
        return true;
    }
}

inline size_t ReadHeader(int fd, std::string& buffer, Net::Clock::time_point deadline, int error)
{
    while (true)
    {
        size_t end = buffer.find("\r\n\r\n");
        if (end != std::string::npos)
        {
            if (end + 4 > kMaxHeader)
            {
                throw HttpError(error, "Слишком большой заголовок");
            }
            return end + 4;
        }
        if (buffer.size() > kMaxHeader)
        {
            throw HttpError(error, "Слишком большой заголовок");
        }
        if (!ReadMore(fd, buffer, deadline))
        {
            throw HttpError(error, "Неполный заголовок");
        }
    }
}

struct Request
{
    std::string host;
    int port = 80;
    std::string authority;
    std::string path;
    std::string upstream;
    std::string key;
    bool readCache = true;
    bool writeCache = true;
};

inline Request ReadRequest(int fd, Net::Clock::time_point deadline)
{
    std::string raw;
    size_t end = ReadHeader(fd, raw, deadline, 400);
    std::istringstream stream(raw.substr(0, end - 2));
    std::string method, target, version, extra, line;
    std::getline(stream, line);
    if (line.empty() || line.back() != '\r')
    {
        throw HttpError(400, "Некорректная строка запроса");
    }
    line.pop_back();
    std::istringstream first(line);
    if (!(first >> method >> target >> version) || (first >> extra) || (version != "HTTP/1.0" && version != "HTTP/1.1"))
    {
        throw HttpError(400, "Некорректная строка запроса");
    }
    if (method != "GET")
    {
        throw HttpError(501, "Поддерживается GET по HTTP");
    }
    Headers headers = ParseHeaders(stream, 400);
    if (headers.count("transfer-encoding") || (headers.count("content-length") && headers.at("content-length") != "0"))
    {
        throw HttpError(400, "Тело GET не поддерживается");
    }
    if (target.starts_with("http://"))
    {
        target.erase(0, 7);
    }
    else if (target.starts_with('/') && !target.starts_with("//"))
    {
        target.erase(0, 1);
    }
    else
    {
        throw HttpError(400, "Ожидался http://host/path или /host/path");
    }
    if (target.empty() || target.find_first_of("\r\n\t #@") != std::string::npos)
    {
        throw HttpError(400, "Некорректный URL");
    }
    for (unsigned char ch : target)
    {
        if (ch < 32 || ch == 127)
        {
            throw HttpError(400, "Некорректный URL");
        }
    }
    Request request;
    size_t path = target.find_first_of("/?");
    request.authority = Lower(target.substr(0, path));
    request.path = path == std::string::npos ? "/" : (target[path] == '?' ? "/" : "") + target.substr(path);
    size_t colon = request.authority.find(':');
    request.host = request.authority.substr(0, colon);
    if (request.host.empty()
        || request.host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != std::string::npos)
    {
        throw HttpError(400, "Некорректный хост (поддерживается IPv4/DNS)");
    }
    if (colon != std::string::npos)
    {
        try
        {
            request.port = Net::Number(request.authority.substr(colon + 1), 1, 65535);
        }
        catch (const std::exception&)
        {
            throw HttpError(400, "Некорректный порт");
        }
    }
    auto hop = HopHeaders(headers);
    request.upstream = "GET " + request.path + " HTTP/1.0\r\nHost: " + request.authority + "\r\nConnection: close\r\n";
    for (const auto& [name, value] : headers)
    {
        if (!hop.count(name) && name != "host" && name != "content-length")
        {
            request.upstream += name + ": " + value + "\r\n";
        }
    }
    request.upstream += "\r\n";
    request.key = request.authority + "\n" + request.upstream;
    for (const auto& name : {"authorization", "cookie", "range", "if-range", "if-none-match", "if-modified-since",
                             "if-match", "if-unmodified-since"})
    {
        if (headers.count(name))
        {
            request.readCache = request.writeCache = false;
        }
    }
    if (headers.count("cache-control"))
    {
        for (const auto& directive : Split(Lower(headers.at("cache-control")), ','))
        {
            if (directive == "no-cache" || directive == "max-age=0")
            {
                request.readCache = false;
            }
            if (directive == "no-store")
            {
                request.readCache = request.writeCache = false;
            }
        }
    }
    if (headers.count("pragma") && Lower(headers.at("pragma")) == "no-cache")
    {
        request.readCache = false;
    }
    return request;
}

struct Response
{
    int status;
    std::string reason;
    Headers headers;
    std::string body;

    std::string Encode() const
    {
        std::string bytes = "HTTP/1.0 " + std::to_string(status) + " " + reason + "\r\n";
        auto hop = HopHeaders(headers);
        for (const auto& [name, value] : headers)
        {
            if (!hop.count(name) && name != "content-length")
            {
                bytes += name + ": " + value + "\r\n";
            }
        }
        return bytes + "Content-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    }
};

inline std::string DecodeChunks(int fd, std::string buffer, Net::Clock::time_point deadline)
{
    std::string body;
    size_t offset = 0;
    auto require = [&](size_t size)
    {
        while (buffer.size() < size)
        {
            if (!ReadMore(fd, buffer, deadline))
            {
                throw HttpError(502, "Обрезанный chunked-ответ");
            }
        }
    };
    while (true)
    {
        size_t end;
        while ((end = buffer.find("\r\n", offset)) == std::string::npos)
        {
            if (buffer.size() - offset > kMaxHeader)
            {
                throw HttpError(502, "Слишком длинный chunk");
            }
            if (!ReadMore(fd, buffer, deadline))
            {
                throw HttpError(502, "Обрезанный chunk");
            }
        }
        std::string number = buffer.substr(offset, end - offset);
        number = number.substr(0, number.find(';'));
        if (number.empty() || number.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos
            || number.size() > 8)
        {
            throw HttpError(502, "Некорректный размер chunk");
        }
        size_t size = std::stoull(number, nullptr, 16);
        offset = end + 2;
        if (!size)
        {
            size_t trailerStart = offset;
            while (true)
            {
                while ((end = buffer.find("\r\n", offset)) == std::string::npos)
                {
                    if (buffer.size() - trailerStart > kMaxHeader)
                    {
                        throw HttpError(502, "Слишком большой trailer");
                    }
                    if (!ReadMore(fd, buffer, deadline))
                    {
                        throw HttpError(502, "Обрезанный trailer");
                    }
                }
                if (end == offset)
                {
                    return body;
                }
                offset = end + 2;
                if (offset - trailerStart > kMaxHeader)
                {
                    throw HttpError(502, "Слишком большой trailer");
                }
            }
        }
        if (size > kMaxObject - body.size())
        {
            throw HttpError(502, "Слишком большой объект");
        }
        require(offset + size + 2);
        if (buffer.compare(offset + size, 2, "\r\n") != 0)
        {
            throw HttpError(502, "Некорректный chunk");
        }
        body.append(buffer, offset, size);
        offset += size + 2;
    }
}

inline Response Fetch(const Request& request, Net::Clock::time_point deadline)
{
    auto upstream = Net::Connect(request.host, request.port, deadline);
    Net::SendAll(upstream.Get(), request.upstream, deadline);
    std::string raw;
    size_t end = ReadHeader(upstream.Get(), raw, deadline, 502);
    std::istringstream stream(raw.substr(0, end - 2));
    std::string line, version;
    std::getline(stream, line);
    if (line.empty() || line.back() != '\r')
    {
        throw HttpError(502, "Некорректный статус");
    }
    line.pop_back();
    std::istringstream first(line);
    Response response{};
    if (!(first >> version >> response.status) || (version != "HTTP/1.0" && version != "HTTP/1.1")
        || response.status < 200 || response.status > 599)
    {
        throw HttpError(502, "Некорректный статус origin");
    }
    std::getline(first, response.reason);
    response.reason = Trim(response.reason);
    for (unsigned char ch : response.reason)
    {
        if (ch < 32 || ch == 127)
        {
            throw HttpError(502, "Некорректный статус");
        }
    }
    response.headers = ParseHeaders(stream, 502);
    response.body = raw.substr(end);
    if (response.status == 204 || response.status == 304)
    {
        response.body.clear();
        return response;
    }
    if (response.headers.count("transfer-encoding"))
    {
        if (response.headers.count("content-length") || Lower(response.headers.at("transfer-encoding")) != "chunked")
        {
            throw HttpError(502, "Неоднозначная длина ответа");
        }
        response.body = DecodeChunks(upstream.Get(), std::move(response.body), deadline);
    }
    else if (response.headers.count("content-length"))
    {
        size_t length;
        try
        {
            length = Net::Number(response.headers.at("content-length"), 0, kMaxObject);
        }
        catch (const std::exception&)
        {
            throw HttpError(502, "Некорректный Content-Length");
        }
        while (response.body.size() < length)
        {
            if (!ReadMore(upstream.Get(), response.body, deadline))
            {
                throw HttpError(502, "Обрезанное тело ответа");
            }
        }
        if (response.body.size() != length)
        {
            throw HttpError(502, "Лишние данные в ответе");
        }
    }
    else
    {
        while (ReadMore(upstream.Get(), response.body, deadline))
        {
        }
    }
    if (response.body.size() > kMaxObject)
    {
        throw HttpError(502, "Слишком большой объект");
    }
    return response;
}
} // namespace Http
