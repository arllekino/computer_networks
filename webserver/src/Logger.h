#pragma once

#include <atomic>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>

class Logger
{
public:
    static void Info(const std::string& message)
    {
        Write(std::cout, message);
    }

    static void Verbose(const std::string& message)
    {
        if (m_isVerbose)
        {
            Write(std::cout, message);
        }
    }

    static void Error(const std::string& message)
    {
        Write(std::cerr, "ОШИБКА: " + message);
    }

    static void SetVerbose(bool isVerbose)
    {
        m_isVerbose = isVerbose;
    }

    static void SetThreadName(const std::string& name)
    {
        m_threadName = name;
    }

private:
    static inline std::mutex m_outputMutex;
    static inline std::atomic<bool> m_isVerbose{true};
    static inline thread_local std::string m_threadName = "main";

    static void Write(std::ostream& stream, const std::string& message)
    {
        auto now = std::chrono::system_clock::now();
        std::time_t seconds = std::chrono::system_clock::to_time_t(now);
        auto milliseconds
            = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
        std::tm local{};
        localtime_r(&seconds, &local);

        std::ostringstream line;
        line << std::put_time(&local, "%H:%M:%S") << "." << std::setw(3) << std::setfill('0') << milliseconds << " ["
             << m_threadName << "] " << message << "\n";

        std::lock_guard<std::mutex> lock(m_outputMutex);
        stream << line.str() << std::flush;
    }
};
