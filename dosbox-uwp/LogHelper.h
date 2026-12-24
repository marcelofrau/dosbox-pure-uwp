#pragma once

#include <spdlog/spdlog.h>
#include <spdlog/sinks/base_sink.h>

// Save real OutputDebugStringA before any macro override, so msvc_sink uses the Win32 API
#pragma push_macro("OutputDebugStringA")
#undef OutputDebugStringA
#include <spdlog/sinks/msvc_sink.h>
#pragma pop_macro("OutputDebugStringA")

#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

struct LogRingEntry
{
    int64_t timestamp_ms;
    int level; // spdlog::level::level_enum
    std::string message;
};

class LogRingSink final : public spdlog::sinks::base_sink<std::mutex>
{
public:
    explicit LogRingSink(size_t maxEntries = 1000) : m_maxEntries(maxEntries) {}

    std::vector<LogRingEntry> Snapshot(size_t maxCount, int minLevel, const std::string& contains)
    {
        std::lock_guard<std::mutex> lk(this->mutex_);
        std::vector<LogRingEntry> out;
        out.reserve(m_entries.size());
        for (const auto& e : m_entries)
        {
            if (e.level < minLevel) continue;
            if (!contains.empty() && e.message.find(contains) == std::string::npos) continue;
            out.push_back(e);
        }
        if (maxCount > 0 && out.size() > maxCount)
            out.erase(out.begin(), out.begin() + (out.size() - maxCount));
        return out;
    }

    size_t Clear()
    {
        std::lock_guard<std::mutex> lk(this->mutex_);
        size_t n = m_entries.size();
        m_entries.clear();
        return n;
    }

    size_t Count()
    {
        std::lock_guard<std::mutex> lk(this->mutex_);
        return m_entries.size();
    }

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override
    {
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            msg.time.time_since_epoch()).count();
        LogRingEntry entry;
        entry.timestamp_ms = ms;
        entry.level = static_cast<int>(msg.level);
        entry.message.assign(msg.payload.data(), msg.payload.size());
        while (!entry.message.empty() && (entry.message.back() == '\n' || entry.message.back() == '\r'))
            entry.message.pop_back();
        if (m_entries.size() >= m_maxEntries)
            m_entries.pop_front();
        m_entries.push_back(std::move(entry));
    }

    void flush_() override {}

private:
    size_t m_maxEntries;
    std::deque<LogRingEntry> m_entries;
};

inline std::shared_ptr<LogRingSink>& LogGetRingSink()
{
    static std::shared_ptr<LogRingSink> s_ring = std::make_shared<LogRingSink>(1000);
    return s_ring;
}

inline void LogPrint(const char* msg)
{
    std::string s(msg);
    if (!s.empty() && s.back() == '\n')
        s.pop_back();
    spdlog::info("{}", s);
}

#define OutputDebugStringA(msg) LogPrint(msg)

inline void LogSetLevel(spdlog::level::level_enum level)
{
    spdlog::set_level(level);
}

inline void LogInit()
{
    auto msvcSink = std::make_shared<spdlog::sinks::msvc_sink_mt>();
    auto ringSink = LogGetRingSink();
    std::vector<spdlog::sink_ptr> sinks = { msvcSink, ringSink };
    auto logger = std::make_shared<spdlog::logger>("dbp", sinks.begin(), sinks.end());
    spdlog::set_default_logger(logger);
#ifdef _DEBUG
    logger->set_level(spdlog::level::debug);
#else
    logger->set_level(spdlog::level::info);
#endif
    spdlog::info("LogInit: msvc_sink + ring_sink(1000) registered");
}

inline void LogShutdown()
{
    spdlog::shutdown();
}
