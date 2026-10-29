#pragma once

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "HttpRequest.h"
#include "HttpResponse.h"
#include "MimeTypes.h"

class RequestHandler
{
public:
    explicit RequestHandler(const std::string& rootDirectory)
    {
        char resolved[PATH_MAX];
        if (realpath(rootDirectory.c_str(), resolved) == nullptr)
        {
            throw std::runtime_error("корневой каталог " + rootDirectory + ": " + std::strerror(errno));
        }
        m_root = resolved;
    }

    HttpResponse Handle(const HttpRequest& request) const
    {
        bool isHead = request.method == "HEAD";
        if (request.method != "GET" && !isHead)
        {
            HttpResponse response = HttpResponse::MakeError(405, request.keepAlive);
            response.extraHeaders.emplace_back("Allow", "GET, HEAD");
            return response;
        }

        std::string filePath;
        int fd = -1;
        int status = OpenFile(request.path, filePath, fd);
        if (status != 200)
        {
            HttpResponse response = HttpResponse::MakeError(status, request.keepAlive);
            response.isHead = isHead;
            return response;
        }

        struct stat info{};
        fstat(fd, &info);

        HttpResponse response;
        response.status = 200;
        response.contentType = MimeTypes::GetContentType(filePath);
        response.file.Reset(fd);
        response.contentLength = static_cast<uint64_t>(info.st_size);
        response.keepAlive = request.keepAlive;
        response.isHead = isHead;
        return response;
    }

    const std::string& GetRoot() const
    {
        return m_root;
    }

private:
    int OpenFile(const std::string& urlPath, std::string& filePath, int& fd) const
    {
        std::string candidate = m_root + urlPath;
        struct stat info{};
        if (stat(candidate.c_str(), &info) == 0 && S_ISDIR(info.st_mode))
        {
            candidate += (candidate.back() == '/' ? "" : "/") + std::string(kIndexFile);
        }

        char resolved[PATH_MAX];
        if (realpath(candidate.c_str(), resolved) == nullptr)
        {
            return errno == EACCES ? 403 : 404;
        }
        filePath = resolved;
        if (filePath != m_root && filePath.compare(0, m_root.size() + 1, m_root + "/") != 0)
        {
            return 404;
        }

        fd = open(filePath.c_str(), O_RDONLY);
        if (fd < 0)
        {
            return errno == EACCES ? 403 : 404;
        }
        if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode))
        {
            close(fd);
            fd = -1;
            return 404;
        }
        return 200;
    }

    std::string m_root;

    static constexpr const char* kIndexFile = "index.html";
};
