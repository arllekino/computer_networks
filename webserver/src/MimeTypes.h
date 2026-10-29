#pragma once

#include <algorithm>
#include <cctype>
#include <map>
#include <string>

class MimeTypes
{
public:
    static std::string GetContentType(const std::string& path)
    {
        static const std::map<std::string, std::string> kTypes = {
            {"html", "text/html; charset=utf-8"},
            {"htm", "text/html; charset=utf-8"},
            {"css", "text/css; charset=utf-8"},
            {"js", "text/javascript; charset=utf-8"},
            {"json", "application/json"},
            {"txt", "text/plain; charset=utf-8"},
            {"md", "text/markdown; charset=utf-8"},
            {"xml", "application/xml"},
            {"jpg", "image/jpeg"},
            {"jpeg", "image/jpeg"},
            {"png", "image/png"},
            {"gif", "image/gif"},
            {"svg", "image/svg+xml"},
            {"ico", "image/x-icon"},
            {"webp", "image/webp"},
            {"pdf", "application/pdf"},
            {"zip", "application/zip"},
            {"wasm", "application/wasm"},
            {"mp4", "video/mp4"},
            {"mp3", "audio/mpeg"},
            {"woff2", "font/woff2"},
        };

        size_t slash = path.find_last_of('/');
        size_t dot = path.find_last_of('.');
        if (dot == std::string::npos || (slash != std::string::npos && dot < slash))
        {
            return "application/octet-stream";
        }

        std::string extension = path.substr(dot + 1);
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c)
        {
            return static_cast<char>(std::tolower(c));
        });
        auto found = kTypes.find(extension);
        return found == kTypes.end() ? "application/octet-stream" : found->second;
    }
};
