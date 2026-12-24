#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dosbox_uwp
{
    class RetroCore;
    class XAudio2Output;

    struct ProbeUiSample
    {
        float update_ms;
        float render_ms;
        float present_ms;
    };

    // Lightweight HTTP/1.1 JSON REST probe server for live diagnostics on Xbox/Windows.
    // Runs on a dedicated idle-sleeping background thread; hot paths only touch atomics.
    class ProbeServer
    {
    public:
        static constexpr int UI_HISTORY_SIZE = 120;

        ProbeServer();
        ~ProbeServer();

        bool Start(uint16_t startPort = 9090, uint16_t endPort = 9099);
        void Stop();

        uint16_t GetPort() const { return m_port.load(std::memory_order_relaxed); }
        bool IsRunning() const { return m_running.load(std::memory_order_relaxed); }

        void SetCore(RetroCore* core) { m_core = core; }
        void SetAudio(XAudio2Output* audio) { m_audio = audio; }
        void SetDeviceFamily(const std::string& family);
        void SetAppVersion(const std::string& version);
        void SetRomInfo(const std::string& romPath, const std::string& romName);
        void SetMenuVisible(bool visible) { m_menuVisible.store(visible, std::memory_order_relaxed); }
        void SetFrameLimitFps(int fps) { m_frameLimitFps.store(fps, std::memory_order_relaxed); }
        void SetUiFps(double fps) { m_uiFps.store(fps, std::memory_order_relaxed); }

        // Called from UI thread (lock-free, ~ns overhead).
        void RecordUpdateMs(float ms) { m_curUpdateMs = ms; }
        void RecordRenderMs(float ms, bool acquiredFrame);
        void RecordPresentMs(float ms);

        void ResetUiCounters();

    private:
        void ServerThreadMain(uint16_t startPort, uint16_t endPort);
        void HandleClient(uintptr_t clientSock);
        std::string DispatchRequest(const std::string& method, const std::string& path,
            const std::string& query, const std::string& body, int& outStatus);

        std::string BuildHelpJson();
        std::string BuildHealthJson();
        std::string BuildStatusJson();
        std::string BuildPerfJson();
        std::string BuildPerfHistoryJson(const std::string& query);
        std::string BuildLogsJson(const std::string& query);
        std::string BuildOptionsJson();
        std::string HandleSetOption(const std::string& query, const std::string& body, int& outStatus);

        std::thread m_thread;
        std::atomic<bool> m_stopRequested{ false };
        std::atomic<bool> m_running{ false };
        std::atomic<uint16_t> m_port{ 0 };
        int64_t m_startTickMs = 0;

        RetroCore* m_core = nullptr;
        XAudio2Output* m_audio = nullptr;

        std::mutex m_metaMutex;
        std::string m_deviceFamily = "unknown";
        std::string m_appVersion = "unknown";
        std::string m_romPath;
        std::string m_romName;

        std::atomic<bool> m_menuVisible{ true };
        std::atomic<int> m_frameLimitFps{ 0 };
        std::atomic<double> m_uiFps{ 0.0 };

        // Lock-free UI perf ring (written on UI thread, read on probe thread).
        ProbeUiSample m_uiRing[UI_HISTORY_SIZE] = {};
        std::atomic<uint64_t> m_uiWriteIdx{ 0 };
        std::atomic<uint64_t> m_uiAcquiredFrames{ 0 };
        std::atomic<uint64_t> m_uiMissedFrames{ 0 };
        float m_curUpdateMs = 0.0f;
        float m_curRenderMs = 0.0f;
    };
}
