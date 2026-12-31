#pragma once
// Pure HTTP/query/stats helpers used by ProbeServer.cpp (no WinSock/WinRT dependencies).

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace dosbox_uwp::probe_detail
{
inline double Round2(double v) { return std::round(v * 100.0) / 100.0; }

inline nlohmann::json ComputeStats(std::vector<float> vals)
{
    if (vals.empty())
        return { {"count", 0}, {"avg", 0.0}, {"min", 0.0}, {"p50", 0.0}, {"p95", 0.0}, {"p99", 0.0}, {"max", 0.0} };

    double sum = 0.0;
    for (float v : vals) sum += v;
    std::sort(vals.begin(), vals.end());
    auto pct = [&](double p) -> double {
        size_t idx = (size_t)std::floor(p * (double)(vals.size() - 1));
        if (idx >= vals.size()) idx = vals.size() - 1;
        return Round2(vals[idx]);
    };
    return {
        {"count", vals.size()},
        {"avg", Round2(sum / (double)vals.size())},
        {"min", Round2(vals.front())},
        {"p50", pct(0.50)},
        {"p95", pct(0.95)},
        {"p99", pct(0.99)},
        {"max", Round2(vals.back())}
    };
}

inline std::string UrlDecode(const std::string& in)
{
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); i++)
    {
        if (in[i] == '+')
        {
            out.push_back(' ');
        }
        else if (in[i] == '%' && i + 2 < in.size())
        {
            char hex[3] = { in[i + 1], in[i + 2], '\0' };
            char* endp = nullptr;
            unsigned long v = strtoul(hex, &endp, 16);
            if (endp == hex + 2)
            {
                out.push_back((char)v);
                i += 2;
            }
            else
            {
                out.push_back(in[i]);
            }
        }
        else
        {
            out.push_back(in[i]);
        }
    }
    return out;
}

inline std::map<std::string, std::string> ParseQuery(const std::string& query)
{
    std::map<std::string, std::string> params;
    size_t pos = 0;
    while (pos < query.size())
    {
        size_t amp = query.find('&', pos);
        if (amp == std::string::npos) amp = query.size();
        std::string pair = query.substr(pos, amp - pos);
        size_t eq = pair.find('=');
        if (eq != std::string::npos)
            params[UrlDecode(pair.substr(0, eq))] = UrlDecode(pair.substr(eq + 1));
        else if (!pair.empty())
            params[UrlDecode(pair)] = "";
        pos = amp + 1;
    }
    return params;
}

inline const char* LevelName(int lv)
{
    switch (lv)
    {
    case 0: return "trace";
    case 1: return "debug";
    case 2: return "info";
    case 3: return "warn";
    case 4: return "error";
    case 5: return "critical";
    default: return "off";
    }
}

inline int ParseLevel(const std::string& s)
{
    if (s == "trace") return 0;
    if (s == "debug") return 1;
    if (s == "info")  return 2;
    if (s == "warn" || s == "warning") return 3;
    if (s == "error" || s == "err") return 4;
    if (s == "critical") return 5;
    return 0;
}

inline const char* ThrottleModeName(int m)
{
    static const char* names[] = { "NONE", "FRAME_STEPPING", "FAST_FORWARD", "SLOW_MOTION", "REWINDING", "VSYNC", "UNBLOCKED" };
    if (m >= 0 && m < (int)(sizeof(names) / sizeof(names[0])))
        return names[m];
    return "UNKNOWN";
}

inline const char* StatusText(int code)
{
    switch (code)
    {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    default:  return "Internal Server Error";
    }
}
} // namespace dosbox_uwp::probe_detail
