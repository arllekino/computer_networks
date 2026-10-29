#pragma once

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "Base64.h"
#include "SmtpError.h"

class MailMessage
{
public:
    enum class LineKind
    {
        Text,
        Payload,
    };
    using LineSink = std::function<void(const std::string& line, LineKind kind)>;

    MailMessage()
        : m_boundary(GenerateBoundary())
    {}

    void SetFrom(const std::string& address, const std::string& name = "")
    {
        m_from = address;
        m_fromName = name;
    }

    void AddRecipient(const std::string& address)
    {
        m_recipients.push_back(address);
    }

    void SetSubject(const std::string& subject)
    {
        m_subject = subject;
    }

    void SetBody(const std::string& body)
    {
        m_body = body;
    }

    void AddAttachment(const std::string& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            throw SmtpError("Не удалось открыть вложение: " + path);
        }

        size_t slash = path.find_last_of('/');
        std::string fileName = slash == std::string::npos ? path : path.substr(slash + 1);
        m_attachments.push_back({path, fileName, GuessContentType(fileName)});
    }

    const std::string& GetFrom() const
    {
        return m_from;
    }

    const std::vector<std::string>& GetRecipients() const
    {
        return m_recipients;
    }

    void Write(const LineSink& sink) const
    {
        WriteHeaders(sink);

        if (m_attachments.empty())
        {
            WriteTextPart(sink);
            return;
        }

        sink("This is a multi-part message in MIME format.", LineKind::Text);
        sink("", LineKind::Text);
        sink("--" + m_boundary, LineKind::Text);
        WriteTextPart(sink);
        for (const Attachment& attachment : m_attachments)
        {
            sink("", LineKind::Text);
            sink("--" + m_boundary, LineKind::Text);
            WriteAttachmentPart(attachment, sink);
        }
        sink("", LineKind::Text);
        sink("--" + m_boundary + "--", LineKind::Text);
    }

private:
    struct Attachment
    {
        std::string path;
        std::string fileName;
        std::string contentType;
    };

    void WriteHeaders(const LineSink& sink) const
    {
        sink("From: " + FormatAddress(m_from, m_fromName), LineKind::Text);

        std::string to;
        for (const std::string& recipient : m_recipients)
        {
            to += (to.empty() ? "" : ", ") + FormatAddress(recipient, "");
        }
        sink("To: " + to, LineKind::Text);

        WriteHeader("Subject", EncodeHeaderWords(m_subject), sink);
        sink("Date: " + FormatDate(), LineKind::Text);
        sink("Message-ID: " + GenerateMessageId(m_from), LineKind::Text);
        sink("MIME-Version: 1.0", LineKind::Text);
        sink("X-Mailer: computer-networks-lab7-smtp-client", LineKind::Text);

        if (!m_attachments.empty())
        {
            sink("Content-Type: multipart/mixed; boundary=\"" + m_boundary + "\"", LineKind::Text);
            sink("", LineKind::Text);
        }
    }

    void WriteTextPart(const LineSink& sink) const
    {
        bool ascii = IsAscii(m_body);
        sink("Content-Type: text/plain; charset=UTF-8", LineKind::Text);
        sink(std::string("Content-Transfer-Encoding: ") + (ascii ? "7bit" : "base64"), LineKind::Text);
        sink("", LineKind::Text);

        if (ascii)
        {
            for (const std::string& line : SplitLines(m_body))
            {
                sink(line, LineKind::Text);
            }
        }
        else
        {
            WriteBase64Lines(m_body, sink);
        }
    }

    void WriteAttachmentPart(const Attachment& attachment, const LineSink& sink) const
    {
        std::string encodedName;
        for (const std::string& word : EncodeHeaderWords(attachment.fileName))
        {
            encodedName += (encodedName.empty() ? "" : " ") + word;
        }

        sink("Content-Type: " + attachment.contentType + "; name=\"" + encodedName + "\"", LineKind::Text);
        sink("Content-Transfer-Encoding: base64", LineKind::Text);
        sink("Content-Disposition: attachment; filename=\"" + encodedName + "\"", LineKind::Text);
        sink("", LineKind::Text);

        std::ifstream file(attachment.path, std::ios::binary);
        if (!file)
        {
            throw SmtpError("Не удалось открыть вложение: " + attachment.path);
        }

        std::string chunk(kFileChunkBytes, '\0');
        while (file)
        {
            file.read(&chunk[0], static_cast<std::streamsize>(chunk.size()));
            std::streamsize received = file.gcount();
            if (received <= 0)
            {
                break;
            }
            WriteBase64Lines(chunk.substr(0, static_cast<size_t>(received)), sink);
        }
    }

    static void WriteHeader(const std::string& name, const std::vector<std::string>& words, const LineSink& sink)
    {
        std::string line = name + ":";
        for (size_t i = 0; i < words.size(); ++i)
        {
            if (i > 0 && line.size() + 1 + words[i].size() > kBase64LineLength)
            {
                sink(line, LineKind::Text);
                line.clear();
            }
            line += " " + words[i];
        }
        sink(line, LineKind::Text);
    }

    static void WriteBase64Lines(const std::string& data, const LineSink& sink)
    {
        std::string encoded = Base64::Encode(data);
        for (size_t offset = 0; offset < encoded.size(); offset += kBase64LineLength)
        {
            sink(encoded.substr(offset, kBase64LineLength), LineKind::Payload);
        }
    }

    static std::vector<std::string> EncodeHeaderWords(const std::string& value)
    {
        if (IsAscii(value))
        {
            return {value};
        }

        std::vector<std::string> words;
        size_t start = 0;
        while (start < value.size())
        {
            size_t end = std::min(start + kEncodedWordBytes, value.size());
            while (end < value.size() && (static_cast<unsigned char>(value[end]) & 0xC0) == 0x80)
            {
                --end;
            }
            words.push_back("=?UTF-8?B?" + Base64::Encode(value.substr(start, end - start)) + "?=");
            start = end;
        }
        return words;
    }

    static std::string FormatAddress(const std::string& address, const std::string& name)
    {
        if (name.empty())
        {
            return "<" + address + ">";
        }
        std::string displayName;
        for (const std::string& word : EncodeHeaderWords(name))
        {
            displayName += (displayName.empty() ? "" : " ") + word;
        }
        if (IsAscii(name))
        {
            displayName = "\"" + displayName + "\"";
        }
        return displayName + " <" + address + ">";
    }

    static std::string GuessContentType(const std::string& fileName)
    {
        static const std::map<std::string, std::string> kTypes = {
            {"txt", "text/plain"},
            {"html", "text/html"},
            {"htm", "text/html"},
            {"csv", "text/csv"},
            {"md", "text/markdown"},
            {"jpg", "image/jpeg"},
            {"jpeg", "image/jpeg"},
            {"png", "image/png"},
            {"gif", "image/gif"},
            {"webp", "image/webp"},
            {"svg", "image/svg+xml"},
            {"pdf", "application/pdf"},
            {"zip", "application/zip"},
            {"json", "application/json"},
            {"doc", "application/msword"},
            {"docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document"},
            {"xls", "application/vnd.ms-excel"},
            {"xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"},
            {"pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation"},
            {"mp3", "audio/mpeg"},
            {"mp4", "video/mp4"},
        };

        size_t dot = fileName.find_last_of('.');
        if (dot != std::string::npos)
        {
            std::string extension = fileName.substr(dot + 1);
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c)
            {
                return static_cast<char>(std::tolower(c));
            });
            auto found = kTypes.find(extension);
            if (found != kTypes.end())
            {
                return found->second;
            }
        }
        return "application/octet-stream";
    }

    static std::string GenerateBoundary()
    {
        std::random_device device;
        std::mt19937_64 generator(device());
        std::ostringstream boundary;
        boundary << "----=_Part_" << std::hex << generator() << generator();
        return boundary.str();
    }

    static std::string GenerateMessageId(const std::string& fromAddress)
    {
        size_t at = fromAddress.find('@');
        std::string domain = at == std::string::npos ? "localhost" : fromAddress.substr(at + 1);

        auto now = std::chrono::system_clock::now().time_since_epoch();
        std::random_device device;
        std::ostringstream id;
        id << "<" << std::chrono::duration_cast<std::chrono::milliseconds>(now).count() << "." << std::hex << device()
           << "@" << domain << ">";
        return id.str();
    }

    static std::string FormatDate()
    {
        std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_r(&now, &local);
        char buffer[64];
        std::strftime(buffer, sizeof(buffer), "%a, %d %b %Y %H:%M:%S %z", &local);
        return buffer;
    }

    static std::vector<std::string> SplitLines(const std::string& text)
    {
        std::vector<std::string> lines;
        std::string line;
        std::istringstream stream(text);
        while (std::getline(stream, line))
        {
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }
            lines.push_back(line);
        }
        return lines;
    }

    static bool IsAscii(const std::string& text)
    {
        return std::all_of(text.begin(), text.end(), [](char c)
        {
            return static_cast<unsigned char>(c) < 0x80;
        });
    }

    std::string m_from;
    std::string m_fromName;
    std::string m_subject;
    std::string m_body;
    std::string m_boundary;
    std::vector<std::string> m_recipients;
    std::vector<Attachment> m_attachments;

    static constexpr size_t kBase64LineBytes = 57;
    static constexpr size_t kBase64LineLength = 76;
    static constexpr size_t kFileChunkBytes = kBase64LineBytes * 1024;
    static constexpr size_t kEncodedWordBytes = 45;
};
