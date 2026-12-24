#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <psapi.h>

#include "ProbeServer.h"
#include "RetroCore.h"
#include "XAudio2Output.h"
#include "SettingsManager.h"
#include "../LogHelper.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>

using namespace dosbox_uwp;
using json = nlohmann::json;

struct DBPS_CoreTelemetry
{
    int      cycles_max;
    int      cycle_auto_adjust;
    int      pmode;
    int      frameskip_max;
    int      vga_mode;
    unsigned src_width;
    unsigned src_height;
    double   src_fps;
    unsigned framecount;
    int      game_running;
    int      osd_active;
    int      throttle_mode;
    float    throttle_rate;
    char     running_program[32];
    char     cpu_decoder[32];
};

extern "C" void DBPS_GetCoreTelemetry(DBPS_CoreTelemetry* out);

namespace
{
    double Round2(double v) { return std::round(v * 100.0) / 100.0; }

    json ComputeStats(std::vector<float> vals)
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

    std::string UrlDecode(const std::string& in)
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

    std::map<std::string, std::string> ParseQuery(const std::string& query)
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

    const char* LevelName(int lv)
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

    int ParseLevel(const std::string& s)
    {
        if (s == "trace") return 0;
        if (s == "debug") return 1;
        if (s == "info")  return 2;
        if (s == "warn" || s == "warning") return 3;
        if (s == "error" || s == "err") return 4;
        if (s == "critical") return 5;
        return 0;
    }

    const char* ThrottleModeName(int m)
    {
        static const char* names[] = { "NONE", "FRAME_STEPPING", "FAST_FORWARD", "SLOW_MOTION", "REWINDING", "VSYNC", "UNBLOCKED" };
        if (m >= 0 && m < (int)(sizeof(names) / sizeof(names[0])))
            return names[m];
        return "UNKNOWN";
    }

    const char* StatusText(int code)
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

    bool SendAll(SOCKET s, const char* data, size_t len)
    {
        size_t sent = 0;
        while (sent < len)
        {
            int n = send(s, data + sent, (int)(len - sent), 0);
            if (n <= 0) return false;
            sent += (size_t)n;
        }
        return true;
    }
}

ProbeServer::ProbeServer() {}

ProbeServer::~ProbeServer()
{
    Stop();
}

bool ProbeServer::Start(uint16_t startPort, uint16_t endPort)
{
    if (m_running.load())
        return true;

    m_stopRequested.store(false);
    m_startTickMs = (int64_t)GetTickCount64();
    m_thread = std::thread(&ProbeServer::ServerThreadMain, this, startPort, endPort);
    return true;
}

void ProbeServer::Stop()
{
    m_stopRequested.store(true);
    if (m_thread.joinable())
        m_thread.join();
    m_running.store(false);
    m_port.store(0);
}

void ProbeServer::SetDeviceFamily(const std::string& family)
{
    std::lock_guard<std::mutex> lk(m_metaMutex);
    m_deviceFamily = family;
}

void ProbeServer::SetAppVersion(const std::string& version)
{
    std::lock_guard<std::mutex> lk(m_metaMutex);
    m_appVersion = version;
}

void ProbeServer::SetRomInfo(const std::string& romPath, const std::string& romName)
{
    std::lock_guard<std::mutex> lk(m_metaMutex);
    m_romPath = romPath;
    m_romName = romName;
}

void ProbeServer::RecordRenderMs(float ms, bool acquiredFrame)
{
    m_curRenderMs = ms;
    if (acquiredFrame)
        m_uiAcquiredFrames.fetch_add(1, std::memory_order_relaxed);
    else
        m_uiMissedFrames.fetch_add(1, std::memory_order_relaxed);
}

void ProbeServer::RecordPresentMs(float ms)
{
    uint64_t idx = m_uiWriteIdx.load(std::memory_order_relaxed);
    auto& s = m_uiRing[idx % UI_HISTORY_SIZE];
    s.update_ms = m_curUpdateMs;
    s.render_ms = m_curRenderMs;
    s.present_ms = ms;
    m_uiWriteIdx.store(idx + 1, std::memory_order_release);
}

void ProbeServer::ResetUiCounters()
{
    m_uiAcquiredFrames.store(0, std::memory_order_relaxed);
    m_uiMissedFrames.store(0, std::memory_order_relaxed);
    m_uiWriteIdx.store(0, std::memory_order_release);
}

void ProbeServer::ServerThreadMain(uint16_t startPort, uint16_t endPort)
{
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        spdlog::error("[Probe] WSAStartup failed");
        return;
    }

    SOCKET listenSock = INVALID_SOCKET;
    uint16_t boundPort = 0;

    for (uint16_t port = startPort; port <= endPort; port++)
    {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET)
            continue;

        int opt = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&opt, sizeof(opt));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons(port);

        if (bind(s, (sockaddr*)&addr, sizeof(addr)) == 0 && listen(s, 8) == 0)
        {
            listenSock = s;
            boundPort = port;
            break;
        }
        closesocket(s);
    }

    if (listenSock == INVALID_SOCKET)
    {
        spdlog::error("[Probe] Failed to bind any port in {}..{}", startPort, endPort);
        WSACleanup();
        return;
    }

    m_port.store(boundPort, std::memory_order_relaxed);
    m_running.store(true, std::memory_order_relaxed);
    spdlog::info("[Probe] HTTP REST server listening on port {}", boundPort);

    while (!m_stopRequested.load(std::memory_order_relaxed))
    {
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(listenSock, &readSet);

        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 200000; // 200ms poll for clean shutdown

        int ready = select(0, &readSet, nullptr, nullptr, &tv);
        if (ready > 0 && FD_ISSET(listenSock, &readSet))
        {
            SOCKET client = accept(listenSock, nullptr, nullptr);
            if (client != INVALID_SOCKET)
            {
                DWORD timeoutMs = 1500;
                setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));
                setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));
                HandleClient((uintptr_t)client);
                closesocket(client);
            }
        }
    }

    closesocket(listenSock);
    WSACleanup();
    m_running.store(false, std::memory_order_relaxed);
    spdlog::info("[Probe] HTTP REST server stopped");
}

void ProbeServer::HandleClient(uintptr_t clientSock)
{
    SOCKET s = (SOCKET)clientSock;
    std::string req;
    req.reserve(2048);
    char buf[2048];
    size_t headerEnd = std::string::npos;
    size_t contentLength = 0;

    while (req.size() < 65536)
    {
        int n = recv(s, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, (size_t)n);

        if (headerEnd == std::string::npos)
        {
            headerEnd = req.find("\r\n\r\n");
            if (headerEnd != std::string::npos)
            {
                std::string headers = req.substr(0, headerEnd);
                std::string lowerHeaders = headers;
                std::transform(lowerHeaders.begin(), lowerHeaders.end(), lowerHeaders.begin(),
                    [](unsigned char c) { return (char)tolower(c); });
                size_t clPos = lowerHeaders.find("content-length:");
                if (clPos != std::string::npos)
                {
                    size_t valStart = clPos + 15;
                    size_t lineEnd = lowerHeaders.find("\r\n", valStart);
                    std::string valStr = lowerHeaders.substr(valStart, lineEnd - valStart);
                    contentLength = (size_t)strtoul(valStr.c_str(), nullptr, 10);
                    if (contentLength > 32768) contentLength = 32768;
                }
            }
        }

        if (headerEnd != std::string::npos && req.size() >= headerEnd + 4 + contentLength)
            break;
    }

    if (req.empty()) return;

    size_t firstLineEnd = req.find("\r\n");
    if (firstLineEnd == std::string::npos) return;
    std::string reqLine = req.substr(0, firstLineEnd);

    std::istringstream iss(reqLine);
    std::string method, target;
    iss >> method >> target;

    std::string path = target;
    std::string query;
    size_t qPos = target.find('?');
    if (qPos != std::string::npos)
    {
        path = target.substr(0, qPos);
        query = target.substr(qPos + 1);
    }

    std::string body;
    if (headerEnd != std::string::npos && contentLength > 0 && req.size() >= headerEnd + 4)
        body = req.substr(headerEnd + 4, contentLength);

    int status = 200;
    std::string respBody;
    if (method == "OPTIONS")
    {
        status = 204;
    }
    else
    {
        respBody = DispatchRequest(method, path, query, body, status);
    }

    std::ostringstream resp;
    resp << "HTTP/1.1 " << status << " " << StatusText(status) << "\r\n"
         << "Content-Type: application/json; charset=utf-8\r\n"
         << "Access-Control-Allow-Origin: *\r\n"
         << "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
         << "Access-Control-Allow-Headers: Content-Type\r\n"
         << "Content-Length: " << respBody.size() << "\r\n"
         << "Connection: close\r\n"
         << "\r\n"
         << respBody;

    std::string out = resp.str();
    SendAll(s, out.data(), out.size());
}

std::string ProbeServer::DispatchRequest(const std::string& method, const std::string& path,
    const std::string& query, const std::string& body, int& outStatus)
{
    try
    {
        if (method == "GET")
        {
            if (path == "/" || path == "/help") return BuildHelpJson();
            if (path == "/health")              return BuildHealthJson();
            if (path == "/status")              return BuildStatusJson();
            if (path == "/perf")                return BuildPerfJson();
            if (path == "/perf/history")        return BuildPerfHistoryJson(query);
            if (path == "/logs")                return BuildLogsJson(query);
            if (path == "/options")             return BuildOptionsJson();
        }
        else if (method == "POST")
        {
            if (path == "/logs/clear")
            {
                size_t cleared = LogGetRingSink()->Clear();
                return json({ {"ok", true}, {"cleared", cleared} }).dump();
            }
            if (path == "/perf/reset")
            {
                RetroCore::ResetPerfCounters();
                ResetUiCounters();
                if (m_audio)
                    m_audio->ResetHealthCounters();
                return json({ {"ok", true} }).dump();
            }
            if (path == "/option")
            {
                return HandleSetOption(query, body, outStatus);
            }
        }

        outStatus = 404;
        return json({ {"error", "not_found"}, {"method", method}, {"path", path} }).dump();
    }
    catch (const std::exception& ex)
    {
        outStatus = 500;
        return json({ {"error", "exception"}, {"detail", ex.what()} }).dump();
    }
}

std::string ProbeServer::BuildHelpJson()
{
    std::string family, version;
    {
        std::lock_guard<std::mutex> lk(m_metaMutex);
        family = m_deviceFamily;
        version = m_appVersion;
    }

    json j = {
        {"service", "dosbox-pure-uwp-probe"},
        {"version", version},
#ifdef _DEBUG
        {"build", "Debug"},
#else
        {"build", "Release"},
#endif
        {"device_family", family},
        {"port", m_port.load()},
        {"uptime_s", Round2((double)(GetTickCount64() - (ULONGLONG)m_startTickMs) / 1000.0)},
        {"endpoints", {
            {"GET /health", "Liveness probe"},
            {"GET /status", "App, ROM, DOSBox core, video, and process memory/CPU snapshot"},
            {"GET /perf", "Emulation, UI/render/present, audio ring, and bottleneck stats"},
            {"GET /perf/history?n=120", "Raw per-frame emulation timing samples (max 240)"},
            {"POST /perf/reset", "Reset perf history and behind/dropped counters"},
            {"GET /logs?n=100&level=info&contains=", "Recent in-memory logs (up to 1000)"},
            {"POST /logs/clear", "Clear in-memory log ring"},
            {"GET /options", "Active core and frontend options"},
            {"POST /option", "Set a core option live (?key=...&value=... or JSON body {key,value})"}
        }}
    };
    return j.dump(2);
}

std::string ProbeServer::BuildHealthJson()
{
    json j = {
        {"ok", true},
        {"port", m_port.load()},
        {"uptime_s", Round2((double)(GetTickCount64() - (ULONGLONG)m_startTickMs) / 1000.0)}
    };
    return j.dump();
}

std::string ProbeServer::BuildStatusJson()
{
    std::string family, version, romPath, romName;
    {
        std::lock_guard<std::mutex> lk(m_metaMutex);
        family = m_deviceFamily;
        version = m_appVersion;
        romPath = m_romPath;
        romName = m_romName;
    }

    DBPS_CoreTelemetry core{};
    bool loaded = m_core && m_core->IsLoaded();
    if (loaded)
        DBPS_GetCoreTelemetry(&core);

    // Process memory & CPU time
    PROCESS_MEMORY_COUNTERS pmc{};
    float workingSetMB = 0.0f;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        workingSetMB = (float)pmc.WorkingSetSize / (1024.0f * 1024.0f);

    FILETIME creation{}, exitTime{}, kernel{}, user{};
    double cpuTimeMs = 0.0;
    if (GetProcessTimes(GetCurrentProcess(), &creation, &exitTime, &kernel, &user))
    {
        ULARGE_INTEGER uk{}, uu{};
        uk.LowPart = kernel.dwLowDateTime; uk.HighPart = kernel.dwHighDateTime;
        uu.LowPart = user.dwLowDateTime;   uu.HighPart = user.dwHighDateTime;
        cpuTimeMs = (double)(uk.QuadPart + uu.QuadPart) / 10000.0;
    }

    json j = {
        {"version", version},
#ifdef _DEBUG
        {"build", "Debug"},
#else
        {"build", "Release"},
#endif
        {"device_family", family},
        {"uptime_s", Round2((double)(GetTickCount64() - (ULONGLONG)m_startTickMs) / 1000.0)},
        {"loaded", loaded},
        {"paused", RetroCore::IsPaused()},
        {"osd_active", RetroCore::IsOSDActive()},
        {"menu_visible", m_menuVisible.load()},
        {"rom_name", romName},
        {"rom_path", romPath},
        {"video", {
            {"width", RetroCore::GetFrameWidth()},
            {"height", RetroCore::GetFrameHeight()},
            {"display_refresh_hz", Round2(RetroCore::s_displayRefreshRate.load())},
            {"vsync", RetroCore::s_vsyncEnabled.load()},
            {"frame_limit_fps", m_frameLimitFps.load()},
            {"scaler", SettingsManager::GetOption("frontend_scaler", "Bilinear")}
        }},
        {"core", {
            {"target_fps", Round2(m_core ? m_core->GetTargetFps() : 60.0)},
            {"emulated_frames", RetroCore::GetEmulatedFrameCount()},
            {"game_running", loaded ? (core.game_running != 0) : false},
            {"running_program", loaded ? std::string(core.running_program) : ""},
            {"cpu_decoder", loaded ? std::string(core.cpu_decoder) : ""},
            {"cycles_max", loaded ? core.cycles_max : 0},
            {"cycle_auto_adjust", loaded ? (core.cycle_auto_adjust != 0) : false},
            {"pmode", loaded ? (core.pmode != 0) : false},
            {"frameskip_max", loaded ? core.frameskip_max : 0},
            {"vga_mode", loaded ? core.vga_mode : 0},
            {"src_width", loaded ? core.src_width : 0},
            {"src_height", loaded ? core.src_height : 0},
            {"src_fps", loaded ? Round2(core.src_fps) : 0.0},
            {"throttle_mode", loaded ? ThrottleModeName(core.throttle_mode) : "NONE"},
            {"throttle_rate", loaded ? Round2(core.throttle_rate) : 0.0}
        }},
        {"process", {
            {"working_set_mb", Round2(workingSetMB)},
            {"cpu_time_ms", Round2(cpuTimeMs)},
            {"log_ring_count", LogGetRingSink()->Count()}
        }}
    };
    return j.dump(2);
}

std::string ProbeServer::BuildPerfJson()
{
    auto emu = RetroCore::GetPerfSnapshot(RetroCore::PERF_HISTORY_SIZE);

    std::vector<float> runMs, audioMs, videoMs, paceWaitMs;
    runMs.reserve(emu.samples.size());
    audioMs.reserve(emu.samples.size());
    videoMs.reserve(emu.samples.size());
    paceWaitMs.reserve(emu.samples.size());
    size_t windowBehind = 0, windowDropped = 0;
    for (const auto& s : emu.samples)
    {
        runMs.push_back(s.run_ms);
        audioMs.push_back(s.audio_ms);
        videoMs.push_back(s.video_ms);
        paceWaitMs.push_back(s.pace_wait_ms);
        if (s.behind) windowBehind++;
        if (s.dropped) windowDropped++;
    }

    // Snapshot UI perf ring
    uint64_t uiWritten = m_uiWriteIdx.load(std::memory_order_acquire);
    size_t uiAvail = (uiWritten < (uint64_t)UI_HISTORY_SIZE) ? (size_t)uiWritten : (size_t)UI_HISTORY_SIZE;
    std::vector<float> updMs, renMs, presMs;
    updMs.reserve(uiAvail);
    renMs.reserve(uiAvail);
    presMs.reserve(uiAvail);
    uint64_t uiStart = uiWritten - uiAvail;
    for (size_t i = 0; i < uiAvail; i++)
    {
        const auto& s = m_uiRing[(uiStart + i) % UI_HISTORY_SIZE];
        updMs.push_back(s.update_ms);
        renMs.push_back(s.render_ms);
        presMs.push_back(s.present_ms);
    }

    DBPS_CoreTelemetry core{};
    bool loaded = m_core && m_core->IsLoaded();
    if (loaded)
        DBPS_GetCoreTelemetry(&core);

    double speedPct = (emu.target_fps > 1.0 && emu.emu_fps > 0.0)
        ? (emu.emu_fps / emu.target_fps) * 100.0 : 0.0;
    double frameBudgetMs = (emu.target_fps > 1.0) ? (1000.0 / emu.target_fps) : 16.67;

    json audioJson = { {"ready", false} };
    if (m_audio)
    {
        uint32_t qFrames = m_audio->GetQueuedFrames();
        audioJson = {
            {"ready", m_audio->IsReady()},
            {"started", m_audio->IsStarted()},
            {"sample_rate", XAudio2Output::SAMPLE_RATE},
            {"ring_ms", XAudio2Output::MAX_BUFFERS * XAudio2Output::LATENCY_MS},
            {"queued_frames", qFrames},
            {"queued_ms", Round2((double)qFrames * 1000.0 / (double)XAudio2Output::SAMPLE_RATE)},
            {"buffers_submitted", m_audio->GetBuffers()},
            {"max_buffers", XAudio2Output::MAX_BUFFERS},
            {"total_consumed", m_audio->GetTotalConsumed()},
            {"underruns", m_audio->GetUnderruns()},
            {"overruns", m_audio->GetOverruns()}
        };
    }

    json j = {
        {"loaded", loaded},
        {"emulation", {
            {"emu_fps", Round2(emu.emu_fps)},
            {"target_fps", Round2(emu.target_fps)},
            {"speed_pct", Round2(speedPct)},
            {"frame_budget_ms", Round2(frameBudgetMs)},
            {"total_frames", emu.total_frames},
            {"pace_behind_total", emu.pace_behind_count},
            {"pace_behind_window", windowBehind},
            {"video_dropped_total", emu.video_dropped_frames},
            {"video_dropped_window", windowDropped},
            {"run_frame_ms", ComputeStats(std::move(runMs))},
            {"audio_write_ms", ComputeStats(std::move(audioMs))},
            {"video_copy_ms", ComputeStats(std::move(videoMs))},
            {"pace_wait_ms", ComputeStats(std::move(paceWaitMs))}
        }},
        {"core", {
            {"running_program", loaded ? std::string(core.running_program) : ""},
            {"cpu_decoder", loaded ? std::string(core.cpu_decoder) : ""},
            {"cycles_max", loaded ? core.cycles_max : 0},
            {"cycle_auto_adjust", loaded ? (core.cycle_auto_adjust != 0) : false},
            {"pmode", loaded ? (core.pmode != 0) : false},
            {"frameskip_max", loaded ? core.frameskip_max : 0},
            {"dos_src_fps", loaded ? Round2(core.src_fps) : 0.0},
            {"dos_src_w", loaded ? core.src_width : 0},
            {"dos_src_h", loaded ? core.src_height : 0},
            {"throttle_mode", loaded ? ThrottleModeName(core.throttle_mode) : "NONE"},
            {"throttle_rate", loaded ? Round2(core.throttle_rate) : 0.0}
        }},
        {"ui", {
            {"ui_fps", Round2(m_uiFps.load())},
            {"vsync", RetroCore::s_vsyncEnabled.load()},
            {"display_refresh_hz", Round2(RetroCore::s_displayRefreshRate.load())},
            {"acquired_frames", m_uiAcquiredFrames.load()},
            {"missed_frames", m_uiMissedFrames.load()},
            {"update_ms", ComputeStats(std::move(updMs))},
            {"render_ms", ComputeStats(std::move(renMs))},
            {"present_ms", ComputeStats(std::move(presMs))}
        }},
        {"audio", audioJson}
    };
    return j.dump(2);
}

std::string ProbeServer::BuildPerfHistoryJson(const std::string& query)
{
    auto params = ParseQuery(query);
    size_t n = 120;
    if (params.count("n"))
    {
        int parsed = atoi(params["n"].c_str());
        if (parsed > 0) n = (size_t)std::min(parsed, RetroCore::PERF_HISTORY_SIZE);
    }

    auto emu = RetroCore::GetPerfSnapshot(n);
    json arr = json::array();
    for (const auto& s : emu.samples)
    {
        arr.push_back({
            {"run_ms", Round2(s.run_ms)},
            {"audio_ms", Round2(s.audio_ms)},
            {"video_ms", Round2(s.video_ms)},
            {"pace_wait_ms", Round2(s.pace_wait_ms)},
            {"behind", s.behind != 0},
            {"dropped", s.dropped != 0}
        });
    }

    json j = {
        {"count", arr.size()},
        {"target_fps", Round2(emu.target_fps)},
        {"emu_fps", Round2(emu.emu_fps)},
        {"samples", arr}
    };
    return j.dump();
}

std::string ProbeServer::BuildLogsJson(const std::string& query)
{
    auto params = ParseQuery(query);
    size_t n = 100;
    if (params.count("n"))
    {
        int parsed = atoi(params["n"].c_str());
        if (parsed > 0) n = (size_t)std::min(parsed, 1000);
    }
    int minLevel = params.count("level") ? ParseLevel(params["level"]) : 0;
    std::string contains = params.count("contains") ? params["contains"] : "";

    auto entries = LogGetRingSink()->Snapshot(n, minLevel, contains);
    json arr = json::array();
    for (const auto& e : entries)
    {
        arr.push_back({
            {"ts_ms", e.timestamp_ms},
            {"level", LevelName(e.level)},
            {"msg", e.message}
        });
    }

    json j = {
        {"count", arr.size()},
        {"total_buffered", LogGetRingSink()->Count()},
        {"logs", arr}
    };
    return j.dump(2);
}

std::string ProbeServer::BuildOptionsJson()
{
    json coreOpts = json::object();
    for (const auto& kv : RetroCore::GetOptionsSnapshot())
        coreOpts[kv.first] = kv.second;

    json settingsOpts = json::object();
    static json* s_collect = nullptr;
    s_collect = &settingsOpts;
    SettingsManager::ForEachOption([](const char* key, const char* value) {
        if (s_collect && key)
            (*s_collect)[key] = value ? value : "";
    });
    s_collect = nullptr;

    json j = {
        {"core_runtime", coreOpts},
        {"settings", settingsOpts}
    };
    return j.dump(2);
}

std::string ProbeServer::HandleSetOption(const std::string& query, const std::string& body, int& outStatus)
{
    auto params = ParseQuery(query);
    std::string key = params.count("key") ? params["key"] : "";
    std::string val = params.count("value") ? params["value"] : "";

    if (key.empty() && !body.empty())
    {
        auto parsed = json::parse(body, nullptr, false);
        if (!parsed.is_discarded() && parsed.is_object())
        {
            if (parsed.contains("key") && parsed["key"].is_string())
                key = parsed["key"].get<std::string>();
            if (parsed.contains("value"))
            {
                if (parsed["value"].is_string())
                    val = parsed["value"].get<std::string>();
                else
                    val = parsed["value"].dump();
            }
        }
    }

    if (key.empty())
    {
        outStatus = 400;
        return json({ {"error", "missing_key"}, {"usage", "POST /option?key=dosbox_pure_cycles&value=max or JSON {key,value}"} }).dump();
    }

    RetroCore::SetOptionValue(key.c_str(), val.c_str());
    spdlog::info("[Probe] SetOptionValue: {} = {}", key, val);
    return json({ {"ok", true}, {"key", key}, {"value", val} }).dump();
}
