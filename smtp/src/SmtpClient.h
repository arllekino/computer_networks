#pragma once

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "Base64.h"
#include "Connection.h"
#include "MailMessage.h"
#include "SmtpError.h"

struct SmtpReply
{
    int code = 0;
    std::vector<std::string> lines;
};

class SmtpClient
{
public:
    explicit SmtpClient(bool verbose = true, bool verifyPeer = true)
        : m_verbose(verbose)
        , m_verifyPeer(verifyPeer)
    {}

    void Connect(const std::string& host, uint16_t port, bool implicitTls = false)
    {
        m_connection.Connect(host, port);
        if (m_verbose)
        {
            std::cout << "* Подключено к " << host << ":" << port << std::endl;
        }

        if (implicitTls)
        {
            m_connection.StartTls(m_verifyPeer);
            if (m_verbose)
            {
                std::cout << "* TLS-соединение установлено" << std::endl;
            }
        }

        SmtpReply greeting = ReadReply();
        ExpectCode(greeting, {220}, "<приветствие>");
    }

    void Hello(const std::string& domain)
    {
        m_heloDomain = domain;
        m_extensions.clear();

        SmtpReply reply = SendCommand("EHLO " + domain, {});
        if (reply.code == 250)
        {
            ParseExtensions(reply);
            return;
        }
        SendCommand("HELO " + domain, {250});
    }

    void StartTls()
    {
        if (m_extensions.count("STARTTLS") == 0)
        {
            throw SmtpError("Сервер не поддерживает STARTTLS");
        }
        SendCommand("STARTTLS", {220});
        m_connection.StartTls(m_verifyPeer);
        if (m_verbose)
        {
            std::cout << "* TLS-соединение установлено" << std::endl;
        }

        Hello(m_heloDomain);
    }

    void Login(const std::string& user, const std::string& password)
    {
        if (!m_connection.IsSecure())
        {
            throw SmtpError("Отказ от AUTH по незашифрованному соединению: используйте --starttls или --ssl");
        }

        std::vector<std::string> mechanisms = GetAuthMechanisms();
        auto supports = [&mechanisms](const std::string& name)
        {
            return std::find(mechanisms.begin(), mechanisms.end(), name) != mechanisms.end();
        };

        if (supports("PLAIN"))
        {
            std::string credentials = std::string(1, '\0') + user + std::string(1, '\0') + password;
            SendCommand("AUTH PLAIN " + Base64::Encode(credentials), {235}, "AUTH PLAIN ********");
        }
        else if (supports("LOGIN"))
        {
            SendCommand("AUTH LOGIN", {334});
            SendCommand(Base64::Encode(user), {334}, Base64::Encode(user) + "  (логин)");
            SendCommand(Base64::Encode(password), {235}, "********  (пароль)");
        }
        else
        {
            throw SmtpError("Сервер не предлагает AUTH PLAIN или AUTH LOGIN");
        }
    }

    void Send(const MailMessage& message)
    {
        if (message.GetRecipients().empty())
        {
            throw SmtpError("Не указан ни один получатель");
        }

        SendCommand("MAIL FROM:<" + message.GetFrom() + ">", {250});
        for (const std::string& recipient : message.GetRecipients())
        {
            SendCommand("RCPT TO:<" + recipient + ">", {250, 251});
        }
        SendCommand("DATA", {354});
        SendMessageData(message);

        SmtpReply reply = ReadReply();
        ExpectCode(reply, {250}, "<конец данных>");
    }

    void Quit()
    {
        SendCommand("QUIT", {221});
        m_connection.Close();
        if (m_verbose)
        {
            std::cout << "* Соединение закрыто" << std::endl;
        }
    }

    bool IsConnected() const
    {
        return m_connection.IsOpen();
    }

private:
    SmtpReply SendCommand(const std::string& command, std::initializer_list<int> expectedCodes,
                          const std::string& logText = "")
    {
        LogClient(logText.empty() ? command : logText);
        m_connection.Write(command + "\r\n");

        SmtpReply reply = ReadReply();
        ExpectCode(reply, expectedCodes, logText.empty() ? command : logText);
        return reply;
    }

    SmtpReply ReadReply()
    {
        SmtpReply reply;
        while (true)
        {
            std::string line = m_connection.ReadLine();
            if (m_verbose)
            {
                std::cout << "S: " << line << std::endl;
            }

            if (line.size() < 3 || !std::isdigit(static_cast<unsigned char>(line[0]))
                || !std::isdigit(static_cast<unsigned char>(line[1]))
                || !std::isdigit(static_cast<unsigned char>(line[2])))
            {
                throw SmtpError("Некорректный ответ сервера: " + line);
            }

            reply.code = std::stoi(line.substr(0, 3));
            reply.lines.push_back(line.size() > 4 ? line.substr(4) : "");

            if (line.size() == 3 || line[3] != '-')
            {
                return reply;
            }
        }
    }

    void SendMessageData(const MailMessage& message)
    {
        std::string buffer;
        size_t payloadLines = 0;

        auto flushPayloadLog = [this, &payloadLines]()
        {
            if (payloadLines > 0)
            {
                LogClient("[base64-данные: " + std::to_string(payloadLines) + " стр.]");
                payloadLines = 0;
            }
        };

        message.Write([&](const std::string& line, MailMessage::LineKind kind)
        {
            if (kind == MailMessage::LineKind::Payload)
            {
                ++payloadLines;
            }
            else
            {
                flushPayloadLog();
                LogClient(line);
            }

            if (!line.empty() && line[0] == '.')
            {
                buffer += '.';
            }
            buffer += line;
            buffer += "\r\n";

            if (buffer.size() >= kDataFlushSize)
            {
                m_connection.Write(buffer);
                buffer.clear();
            }
        });
        flushPayloadLog();

        LogClient(".");
        buffer += ".\r\n";
        m_connection.Write(buffer);
    }

    void ParseExtensions(const SmtpReply& reply)
    {
        for (size_t i = 1; i < reply.lines.size(); ++i)
        {
            const std::string& line = reply.lines[i];
            size_t space = line.find(' ');
            std::string keyword = ToUpper(line.substr(0, space));
            std::string parameters = space == std::string::npos ? "" : line.substr(space + 1);
            m_extensions[keyword] = parameters;
        }
    }

    std::vector<std::string> GetAuthMechanisms() const
    {
        auto found = m_extensions.find("AUTH");
        if (found == m_extensions.end())
        {
            throw SmtpError("Сервер не поддерживает AUTH");
        }

        std::vector<std::string> mechanisms;
        std::istringstream stream(found->second);
        std::string mechanism;
        while (stream >> mechanism)
        {
            mechanisms.push_back(ToUpper(mechanism));
        }
        return mechanisms;
    }

    void LogClient(const std::string& line) const
    {
        if (m_verbose)
        {
            std::cout << "C: " << line << std::endl;
        }
    }

    static void ExpectCode(const SmtpReply& reply, std::initializer_list<int> expectedCodes,
                           const std::string& command)
    {
        if (expectedCodes.size() == 0)
        {
            return;
        }
        if (std::find(expectedCodes.begin(), expectedCodes.end(), reply.code) != expectedCodes.end())
        {
            return;
        }

        std::string text = reply.lines.empty() ? "" : reply.lines.back();
        throw SmtpError("Команда \"" + command + "\": сервер ответил " + std::to_string(reply.code) + " " + text);
    }

    static std::string ToUpper(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c)
        {
            return static_cast<char>(std::toupper(c));
        });
        return text;
    }

    Connection m_connection;
    std::map<std::string, std::string> m_extensions;
    std::string m_heloDomain;
    bool m_verbose;
    bool m_verifyPeer;

    static constexpr size_t kDataFlushSize = 64 * 1024;
};
