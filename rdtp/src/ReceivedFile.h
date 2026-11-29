#pragma once

#include <stdexcept>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <string>

class ReceivedFile
{
public:
    explicit ReceivedFile(const std::string& destination)
        : m_destination(destination)
        , m_partial(destination + ".part." + std::to_string(getpid()))
    {
    }
    ~ReceivedFile()
    {
        m_output.close();
        std::error_code error;
        std::filesystem::remove(m_partial, error);
    }

    ReceivedFile(const ReceivedFile&) = delete;
    ReceivedFile& operator=(const ReceivedFile&) = delete;

    void Open()
    {
        m_output.open(m_partial, std::ios::binary | std::ios::trunc);
        if (!m_output)
        {
            throw std::runtime_error("Не удалось создать " + m_partial.string());
        }
    }

    void Write(const std::string& bytes)
    {
        m_output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!m_output)
        {
            throw std::runtime_error("Ошибка записи файла");
        }
    }

    void Commit()
    {
        m_output.close();
        if (!m_output)
        {
            throw std::runtime_error("Ошибка закрытия файла");
        }
        std::filesystem::rename(m_partial, m_destination);
    }

private:
    std::filesystem::path m_destination;
    std::filesystem::path m_partial;
    std::ofstream m_output;
};
