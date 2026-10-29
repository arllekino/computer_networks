#pragma once

#include <cerrno>
#include <string>

#include <netdb.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "SmtpError.h"

class Connection
{
public:
    Connection()
        : m_socket(-1)
        , m_sslContext(nullptr)
        , m_ssl(nullptr)
    {}

    ~Connection()
    {
        Close();
    }

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    void Connect(const std::string& host, uint16_t port)
    {
        Close();

        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;

        addrinfo* addresses = nullptr;
        int status = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &addresses);
        if (status != 0)
        {
            throw SmtpError("Не удалось разрешить имя " + host + ": " + gai_strerror(status));
        }

        std::string lastError = "нет адресов";
        for (addrinfo* address = addresses; address != nullptr; address = address->ai_next)
        {
            int fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
            if (fd < 0)
            {
                lastError = std::strerror(errno);
                continue;
            }
            if (connect(fd, address->ai_addr, address->ai_addrlen) == 0)
            {
                m_socket = fd;
                break;
            }
            lastError = std::strerror(errno);
            close(fd);
        }
        freeaddrinfo(addresses);

        if (m_socket < 0)
        {
            throw SmtpError("Не удалось подключиться к " + host + ":" + std::to_string(port) + ": " + lastError);
        }
        m_host = host;
        timeval timeout{};
        timeout.tv_sec = kTimeoutSeconds;
        setsockopt(m_socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        setsockopt(m_socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    }

    void StartTls(bool verifyPeer)
    {
        if (!IsOpen())
        {
            throw SmtpError("StartTls: соединение не установлено");
        }
        if (IsSecure())
        {
            throw SmtpError("StartTls: TLS уже включён");
        }

        m_sslContext = SSL_CTX_new(TLS_client_method());
        if (m_sslContext == nullptr)
        {
            throw SmtpError("SSL_CTX_new: " + GetOpenSslError());
        }
        SSL_CTX_set_min_proto_version(m_sslContext, TLS1_2_VERSION);

        if (verifyPeer)
        {
            SSL_CTX_set_verify(m_sslContext, SSL_VERIFY_PEER, nullptr);
            if (SSL_CTX_set_default_verify_paths(m_sslContext) != 1)
            {
                FreeTls();
                throw SmtpError("Не удалось загрузить корневые сертификаты: " + GetOpenSslError());
            }
        }

        m_ssl = SSL_new(m_sslContext);
        if (m_ssl == nullptr)
        {
            FreeTls();
            throw SmtpError("SSL_new: " + GetOpenSslError());
        }
        SSL_set_fd(m_ssl, m_socket);
        SSL_set_tlsext_host_name(m_ssl, m_host.c_str());
        if (verifyPeer)
        {
            SSL_set1_host(m_ssl, m_host.c_str());
        }

        if (SSL_connect(m_ssl) != 1)
        {
            std::string error = GetOpenSslError();
            long verifyResult = SSL_get_verify_result(m_ssl);
            if (verifyResult != X509_V_OK)
            {
                error += " (" + std::string(X509_verify_cert_error_string(verifyResult)) + ")";
            }
            Close();
            throw SmtpError("TLS-рукопожатие не удалось: " + error);
        }
        m_readBuffer.clear();
    }

    void Write(const std::string& data)
    {
        WriteRaw(data.data(), data.size());
    }

    std::string ReadLine()
    {
        char buffer[kReadChunkSize];
        size_t lineEnd;
        while ((lineEnd = m_readBuffer.find('\n')) == std::string::npos)
        {
            size_t received = ReadRaw(buffer, sizeof(buffer));
            if (received == 0)
            {
                throw SmtpError("Сервер закрыл соединение");
            }
            m_readBuffer.append(buffer, received);
        }

        std::string line = m_readBuffer.substr(0, lineEnd);
        m_readBuffer.erase(0, lineEnd + 1);
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        return line;
    }

    void Close()
    {
        if (m_ssl != nullptr && SSL_is_init_finished(m_ssl))
        {
            SSL_shutdown(m_ssl);
        }
        FreeTls();
        if (m_socket >= 0)
        {
            close(m_socket);
            m_socket = -1;
        }
        m_readBuffer.clear();
    }

    bool IsOpen() const
    {
        return m_socket >= 0;
    }

    bool IsSecure() const
    {
        return m_ssl != nullptr;
    }

private:
    size_t ReadRaw(char* buffer, size_t size)
    {
        if (!IsOpen())
        {
            throw SmtpError("Чтение из закрытого соединения");
        }

        if (m_ssl != nullptr)
        {
            int received = SSL_read(m_ssl, buffer, static_cast<int>(size));
            if (received > 0)
            {
                return static_cast<size_t>(received);
            }
            int error = SSL_get_error(m_ssl, received);
            if (error == SSL_ERROR_ZERO_RETURN)
            {
                return 0;
            }
            if ((error == SSL_ERROR_WANT_READ || error == SSL_ERROR_SYSCALL)
                && (errno == EAGAIN || errno == EWOULDBLOCK))
            {
                throw SmtpError("Таймаут ожидания ответа сервера");
            }
            throw SmtpError("SSL_read: " + GetOpenSslError());
        }

        while (true)
        {
            ssize_t received = read(m_socket, buffer, size);
            if (received >= 0)
            {
                return static_cast<size_t>(received);
            }
            if (errno == EINTR)
            {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                throw SmtpError("Таймаут ожидания ответа сервера");
            }
            throw SmtpError(std::string("read: ") + std::strerror(errno));
        }
    }

    void WriteRaw(const char* data, size_t size)
    {
        if (!IsOpen())
        {
            throw SmtpError("Запись в закрытое соединение");
        }

        size_t sent = 0;
        while (sent < size)
        {
            if (m_ssl != nullptr)
            {
                int written = SSL_write(m_ssl, data + sent, static_cast<int>(size - sent));
                if (written <= 0)
                {
                    throw SmtpError("SSL_write: " + GetOpenSslError());
                }
                sent += static_cast<size_t>(written);
                continue;
            }

            ssize_t written = write(m_socket, data + sent, size - sent);
            if (written < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                throw SmtpError(std::string("write: ") + std::strerror(errno));
            }
            sent += static_cast<size_t>(written);
        }
    }

    void FreeTls()
    {
        if (m_ssl != nullptr)
        {
            SSL_free(m_ssl);
            m_ssl = nullptr;
        }
        if (m_sslContext != nullptr)
        {
            SSL_CTX_free(m_sslContext);
            m_sslContext = nullptr;
        }
    }

    static std::string GetOpenSslError()
    {
        unsigned long code = ERR_get_error();
        if (code == 0)
        {
            return "неизвестная ошибка OpenSSL";
        }
        char buffer[256];
        ERR_error_string_n(code, buffer, sizeof(buffer));
        ERR_clear_error();
        return buffer;
    }

    int m_socket;
    SSL_CTX* m_sslContext;
    SSL* m_ssl;
    std::string m_host;
    std::string m_readBuffer;

    static constexpr int kTimeoutSeconds = 30;
    static constexpr size_t kReadChunkSize = 4096;
};
