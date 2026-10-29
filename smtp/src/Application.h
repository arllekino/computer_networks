#pragma once

#include <charconv>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <unistd.h>

#include "MailMessage.h"
#include "SmtpClient.h"
#include "SmtpError.h"

class Application
{
public:
    int Run(int argc, char** argv)
    {
        try
        {
            ParseArguments(argc, argv);
        }
        catch (const std::exception& error)
        {
            std::cerr << "Ошибка: " << error.what() << "\n\n";
            PrintUsage(argv[0]);
            return 2;
        }

        SmtpClient client(m_verbose, m_verifyPeer);
        try
        {
            MailMessage message = BuildMessage();
            std::string password = m_user.empty() ? "" : GetPassword();

            client.Connect(m_host, m_port, m_useSsl);
            client.Hello(GetHeloDomain());
            if (m_useStartTls)
            {
                client.StartTls();
            }
            if (!m_user.empty())
            {
                client.Login(m_user, password);
            }
            client.Send(message);
            client.Quit();
        }
        catch (const SmtpError& error)
        {
            std::cerr << "Ошибка SMTP: " << error.what() << std::endl;
            if (client.IsConnected())
            {
                try
                {
                    client.Quit();
                }
                catch (const SmtpError&)
                {}
            }
            return 1;
        }

        std::cout << "Письмо успешно отправлено" << std::endl;
        return 0;
    }

private:
    void ParseArguments(int argc, char** argv)
    {
        auto requireValue = [&](int& index) -> std::string
        {
            if (index + 1 >= argc)
            {
                throw std::invalid_argument(std::string("не указано значение для ") + argv[index]);
            }
            return argv[++index];
        };

        for (int i = 1; i < argc; ++i)
        {
            std::string argument = argv[i];
            if (argument == "-h" || argument == "--help")
            {
                PrintUsage(argv[0]);
                std::exit(0);
            }
            else if (argument == "--server")
            {
                m_host = requireValue(i);
            }
            else if (argument == "--port")
            {
                std::string value = requireValue(i);
                int port = 0;
                auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), port);
                if (error != std::errc() || end != value.data() + value.size() || port <= 0 || port > 65535)
                {
                    throw std::invalid_argument("некорректный порт");
                }
                m_port = static_cast<uint16_t>(port);
            }
            else if (argument == "--from")
            {
                m_from = requireValue(i);
            }
            else if (argument == "--from-name")
            {
                m_fromName = requireValue(i);
            }
            else if (argument == "--to")
            {
                m_recipients.push_back(requireValue(i));
            }
            else if (argument == "--subject")
            {
                m_subject = requireValue(i);
            }
            else if (argument == "--body")
            {
                m_body = requireValue(i);
            }
            else if (argument == "--body-file")
            {
                m_body = ReadFile(requireValue(i));
            }
            else if (argument == "--attach")
            {
                m_attachments.push_back(requireValue(i));
            }
            else if (argument == "--user")
            {
                m_user = requireValue(i);
            }
            else if (argument == "--helo")
            {
                m_heloDomain = requireValue(i);
            }
            else if (argument == "--starttls")
            {
                m_useStartTls = true;
            }
            else if (argument == "--ssl")
            {
                m_useSsl = true;
            }
            else if (argument == "--insecure")
            {
                m_verifyPeer = false;
            }
            else if (argument == "--quiet")
            {
                m_verbose = false;
            }
            else
            {
                throw std::invalid_argument("неизвестный аргумент " + argument);
            }
        }

        if (m_host.empty() || m_from.empty() || m_recipients.empty())
        {
            throw std::invalid_argument("обязательны --server, --from и хотя бы один --to");
        }
        if (m_useSsl && m_useStartTls)
        {
            throw std::invalid_argument("--ssl и --starttls взаимоисключающие");
        }
    }

    MailMessage BuildMessage() const
    {
        MailMessage message;
        message.SetFrom(m_from, m_fromName);
        for (const std::string& recipient : m_recipients)
        {
            message.AddRecipient(recipient);
        }
        message.SetSubject(m_subject);
        message.SetBody(m_body);
        for (const std::string& path : m_attachments)
        {
            message.AddAttachment(path);
        }
        return message;
    }

    std::string GetPassword() const
    {
        if (const char* password = std::getenv("SMTP_PASSWORD"))
        {
            return password;
        }
        const char* password = getpass("Пароль SMTP: ");
        if (password == nullptr)
        {
            throw SmtpError("Не удалось прочитать пароль");
        }
        return password;
    }

    std::string GetHeloDomain() const
    {
        if (!m_heloDomain.empty())
        {
            return m_heloDomain;
        }
        char hostName[256] = {};
        if (gethostname(hostName, sizeof(hostName) - 1) == 0 && hostName[0] != '\0')
        {
            return hostName;
        }
        return "localhost";
    }

    static std::string ReadFile(const std::string& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            throw std::invalid_argument("не удалось открыть " + path);
        }
        std::ostringstream content;
        content << file.rdbuf();
        return content.str();
    }

    static void PrintUsage(const char* program)
    {
        std::cout << "Использование: " << program << " --server HOST --from ADDR --to ADDR [опции]\n"
                  << "\n"
                  << "  --server HOST       SMTP-сервер\n"
                  << "  --port N            порт (по умолчанию 25)\n"
                  << "  --from ADDR         адрес отправителя (MAIL FROM и заголовок From)\n"
                  << "  --from-name NAME    отображаемое имя отправителя\n"
                  << "  --to ADDR           получатель (можно указать несколько раз)\n"
                  << "  --subject TEXT      тема письма\n"
                  << "  --body TEXT         текст письма\n"
                  << "  --body-file PATH    текст письма из файла\n"
                  << "  --attach PATH       вложение (можно указать несколько раз)\n"
                  << "  --starttls          перейти на TLS командой STARTTLS (порт 587)\n"
                  << "  --ssl               TLS сразу после подключения (SMTPS, порт 465)\n"
                  << "  --user LOGIN        логин для AUTH; пароль из $SMTP_PASSWORD или с клавиатуры\n"
                  << "  --helo DOMAIN       имя клиента для EHLO/HELO (по умолчанию hostname)\n"
                  << "  --insecure          не проверять сертификат сервера\n"
                  << "  --quiet             не печатать лог SMTP-сессии\n";
    }

    std::string m_host;
    uint16_t m_port = 25;
    std::string m_from;
    std::string m_fromName;
    std::vector<std::string> m_recipients;
    std::string m_subject = "Test";
    std::string m_body = "Hello! This is test message!";
    std::vector<std::string> m_attachments;
    std::string m_user;
    std::string m_heloDomain;
    bool m_useStartTls = false;
    bool m_useSsl = false;
    bool m_verifyPeer = true;
    bool m_verbose = true;
};
