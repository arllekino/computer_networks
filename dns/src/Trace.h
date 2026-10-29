#pragma once

#include <iostream>
#include <string>

class Trace
{
public:
    explicit Trace(bool isEnabled)
        : m_isEnabled(isEnabled)
        , m_depth(0)
    {}

    void Log(const std::string& message) const
    {
        if (m_isEnabled)
        {
            if (message.empty())
            {
                std::cerr << ";;\n";
                return;
            }
            std::cerr << ";; " << std::string(static_cast<size_t>(m_depth) * 4, ' ') << message << "\n";
        }
    }

    void Indent()
    {
        ++m_depth;
    }

    void Unindent()
    {
        --m_depth;
    }

private:
    bool m_isEnabled;
    int m_depth;
};

class TraceIndent
{
public:
    explicit TraceIndent(Trace& trace)
        : m_trace(trace)
    {
        m_trace.Indent();
    }

    ~TraceIndent()
    {
        m_trace.Unindent();
    }

    TraceIndent(const TraceIndent&) = delete;
    TraceIndent& operator=(const TraceIndent&) = delete;

private:
    Trace& m_trace;
};
