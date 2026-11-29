#pragma once

#include <cctype>
#include <cstdint>
#include <map>
#include <set>
#include <sstream>
#include <string_view>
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
inline constexpr int kPort = 80;
inline constexpr int kOk = 200;
inline constexpr int kNoContent = 204;
inline constexpr int kNotModified = 304;
inline constexpr int kBadRequest = 400;
inline constexpr int kNotImplemented = 501;
inline constexpr int kBadGateway = 502;
inline constexpr int kGatewayTimeout = 504;
inline constexpr int kLastStatus = 599;
inline constexpr unsigned char kFirstPrintableCharacter = 32;
inline constexpr unsigned char kDeleteCharacter = 127;
inline constexpr size_t kReceiveBufferSize = 16 * Net::kKiB;
inline constexpr size_t kMaxChunkSizeDigits = sizeof(uint32_t) * 2;
inline constexpr int kHexBase = 16;
inline constexpr std::string_view kScheme = "http://";
inline constexpr std::string_view kLineEnd = "\r\n";
inline constexpr std::string_view kHeaderEnd = "\r\n\r\n";
constexpr size_t kMaxHeader = 32 * Net::kKiB;
constexpr size_t kMaxObject = 64 * Net::kKiB * Net::kKiB;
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
            if ((ch < kFirstPrintableCharacter && ch != '\t') || ch == kDeleteCharacter)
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
            throw HttpError(kGatewayTimeout, "Тайм-аут чтения");
        }
        char bytes[kReceiveBufferSize];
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
            throw HttpError(kBadGateway, "Объект превышает 64 MiB");
        }
        return true;
    }
}

inline size_t ReadHeader(int fd, std::string& buffer, Net::Clock::time_point deadline, int error)
{
    while (true)
    {
        size_t end = buffer.find(kHeaderEnd);
        if (end != std::string::npos)
        {
            if (end + kHeaderEnd.size() > kMaxHeader)
            {
                throw HttpError(error, "Слишком большой заголовок");
            }
            return end + kHeaderEnd.size();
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
    int port = kPort;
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
    size_t end = ReadHeader(fd, raw, deadline, kBadRequest);
    std::istringstream stream(raw.substr(0, end - kLineEnd.size()));
    std::string method, target, version, extra, line;
    std::getline(stream, line);
    if (line.empty() || line.back() != '\r')
    {
        throw HttpError(kBadRequest, "Некорректная строка запроса");
    }
    line.pop_back();
    std::istringstream first(line);
    if (!(first >> method >> target >> version) || (first >> extra) || (version != "HTTP/1.0" && version != "HTTP/1.1"))
    {
        throw HttpError(kBadRequest, "Некорректная строка запроса");
    }
    if (method != "GET")
    {
        throw HttpError(kNotImplemented, "Поддерживается GET по HTTP");
    }
    Headers headers = ParseHeaders(stream, kBadRequest);
    if (headers.count("transfer-encoding") || (headers.count("content-length") && headers.at("content-length") != "0"))
    {
        throw HttpError(kBadRequest, "Тело GET не поддерживается");
    }
    if (target.starts_with(kScheme))
    {
        target.erase(0, kScheme.size());
    }
    else if (target.starts_with('/') && !target.starts_with("//"))
    {
        target.erase(0, 1);
    }
    else
    {
        throw HttpError(kBadRequest, "Ожидался http://host/path или /host/path");
    }
    if (target.empty() || target.find_first_of("\r\n\t #@") != std::string::npos)
    {
        throw HttpError(kBadRequest, "Некорректный URL");
    }
    for (unsigned char ch : target)
    {
        if (ch < kFirstPrintableCharacter || ch == kDeleteCharacter)
        {
            throw HttpError(kBadRequest, "Некорректный URL");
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
        throw HttpError(kBadRequest, "Некорректный хост (поддерживается IPv4/DNS)");
    }
    if (colon != std::string::npos)
    {
        try
        {
            request.port = Net::Number(request.authority.substr(colon + 1), 1, Net::kMaxPort);
        }
        catch (const std::exception&)
        {
            throw HttpError(kBadRequest, "Некорректный порт");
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
                throw HttpError(kBadGateway, "Обрезанный chunked-ответ");
            }
        }
    };
    while (true)
    {
        size_t end;
        while ((end = buffer.find(kLineEnd, offset)) == std::string::npos)
        {
            if (buffer.size() - offset > kMaxHeader)
            {
                throw HttpError(kBadGateway, "Слишком длинный chunk");
            }
            if (!ReadMore(fd, buffer, deadline))
            {
                throw HttpError(kBadGateway, "Обрезанный chunk");
            }
        }
        std::string number = buffer.substr(offset, end - offset);
        number = number.substr(0, number.find(';'));
        if (number.empty() || number.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos
            || number.size() > kMaxChunkSizeDigits)
        {
            throw HttpError(kBadGateway, "Некорректный размер chunk");
        }
        size_t size = std::stoull(number, nullptr, kHexBase);
        offset = end + kLineEnd.size();
        if (!size)
        {
            size_t trailerStart = offset;
            while (true)
            {
                while ((end = buffer.find(kLineEnd, offset)) == std::string::npos)
                {
                    if (buffer.size() - trailerStart > kMaxHeader)
                    {
                        throw HttpError(kBadGateway, "Слишком большой trailer");
                    }
                    if (!ReadMore(fd, buffer, deadline))
                    {
                        throw HttpError(kBadGateway, "Обрезанный trailer");
                    }
                }
                if (end == offset)
                {
                    return body;
                }
                offset = end + kLineEnd.size();
                if (offset - trailerStart > kMaxHeader)
                {
                    throw HttpError(kBadGateway, "Слишком большой trailer");
                }
            }
        }
        if (size > kMaxObject - body.size())
        {
            throw HttpError(kBadGateway, "Слишком большой объект");
        }
        require(offset + size + kLineEnd.size());
        if (buffer.compare(offset + size, kLineEnd.size(), kLineEnd) != 0)
        {
            throw HttpError(kBadGateway, "Некорректный chunk");
        }
        body.append(buffer, offset, size);
        offset += size + kLineEnd.size();
    }
}

inline Response Fetch(const Request& request, Net::Clock::time_point deadline)
{
    auto upstream = Net::Connect(request.host, request.port, deadline);
    Net::SendAll(upstream.Get(), request.upstream, deadline);
    std::string raw;
    size_t end = ReadHeader(upstream.Get(), raw, deadline, kBadGateway);
    std::istringstream stream(raw.substr(0, end - kLineEnd.size()));
    std::string line, version;
    std::getline(stream, line);
    if (line.empty() || line.back() != '\r')
    {
        throw HttpError(kBadGateway, "Некорректный статус");
    }
    line.pop_back();
    std::istringstream first(line);
    Response response{};
    if (!(first >> version >> response.status) || (version != "HTTP/1.0" && version != "HTTP/1.1")
        || response.status < kOk || response.status > kLastStatus)
    {
        throw HttpError(kBadGateway, "Некорректный статус origin");
    }
    std::getline(first, response.reason);
    response.reason = Trim(response.reason);
    for (unsigned char ch : response.reason)
    {
        if (ch < kFirstPrintableCharacter || ch == kDeleteCharacter)
        {
            throw HttpError(kBadGateway, "Некорректный статус");
        }
    }
    response.headers = ParseHeaders(stream, kBadGateway);
    response.body = raw.substr(end);
    if (response.status == kNoContent || response.status == kNotModified)
    {
        response.body.clear();
        return response;
    }
    if (response.headers.count("transfer-encoding"))
    {
        if (response.headers.count("content-length") || Lower(response.headers.at("transfer-encoding")) != "chunked")
        {
            throw HttpError(kBadGateway, "Неоднозначная длина ответа");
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
            throw HttpError(kBadGateway, "Некорректный Content-Length");
        }
        while (response.body.size() < length)
        {
            if (!ReadMore(upstream.Get(), response.body, deadline))
            {
                throw HttpError(kBadGateway, "Обрезанное тело ответа");
            }
        }
        if (response.body.size() != length)
        {
            throw HttpError(kBadGateway, "Лишние данные в ответе");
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
        throw HttpError(kBadGateway, "Слишком большой объект");
    }
    return response;
}
} // namespace Http
