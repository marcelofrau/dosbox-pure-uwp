#include "pch.h"
#include "RetroCore.h"
#include "SettingsManager.h"
#include "libretro.h"
#include "XAudio2Output.h"
#include <vfs/vfs.h>
#include <vfs/vfs_implementation.h>

#include <cstring>
#include <algorithm>
#include <cstdarg>
#include <string>
#include <vector>
#include <chrono>
#include <windows.h>

static retro_vfs_interface uwp_vfs_iface = {
    reinterpret_cast<retro_vfs_get_path_t>(retro_vfs_file_get_path_impl),
    reinterpret_cast<retro_vfs_open_t>(retro_vfs_file_open_impl),
    reinterpret_cast<retro_vfs_close_t>(retro_vfs_file_close_impl),
    reinterpret_cast<retro_vfs_size_t>(retro_vfs_file_size_impl),
    reinterpret_cast<retro_vfs_tell_t>(retro_vfs_file_tell_impl),
    reinterpret_cast<retro_vfs_seek_t>(retro_vfs_file_seek_impl),
    reinterpret_cast<retro_vfs_read_t>(retro_vfs_file_read_impl),
    reinterpret_cast<retro_vfs_write_t>(retro_vfs_file_write_impl),
    reinterpret_cast<retro_vfs_flush_t>(retro_vfs_file_flush_impl),
    reinterpret_cast<retro_vfs_remove_t>(retro_vfs_file_remove_impl),
    reinterpret_cast<retro_vfs_rename_t>(retro_vfs_file_rename_impl),
    reinterpret_cast<retro_vfs_truncate_t>(retro_vfs_file_truncate_impl),
    reinterpret_cast<retro_vfs_stat_t>(retro_vfs_stat_impl),
    reinterpret_cast<retro_vfs_mkdir_t>(retro_vfs_mkdir_impl),
    reinterpret_cast<retro_vfs_opendir_t>(retro_vfs_opendir_impl),
    reinterpret_cast<retro_vfs_readdir_t>(retro_vfs_readdir_impl),
    reinterpret_cast<retro_vfs_dirent_get_name_t>(retro_vfs_dirent_get_name_impl),
    reinterpret_cast<retro_vfs_dirent_is_dir_t>(retro_vfs_dirent_is_dir_impl),
    reinterpret_cast<retro_vfs_closedir_t>(retro_vfs_closedir_impl)
};

#include "dosbox_pure_sta.h"

using namespace dosbox_uwp;

// OSD active flag lives in the core; only the emulation thread reads it
// (right after retro_run), then propagates to the atomic below.
extern "C" bool g_dbp_osd_active;

// --- static state ---
std::atomic<bool> RetroCore::s_loaded{ false };
std::atomic<bool> RetroCore::s_initialized{ false };
std::atomic<bool> RetroCore::s_stopRequested{ false };
std::atomic<bool> RetroCore::s_shutdownRequested{ false };
std::atomic<bool> RetroCore::s_paused{ false };
std::atomic<bool> RetroCore::s_emuUnloaded{ false };
std::atomic<bool> RetroCore::s_loadInProgress{ false };
std::atomic<int> RetroCore::s_loadResult{ -1 };
std::atomic<bool> RetroCore::s_osdActive{ false };
std::atomic<uint64_t> RetroCore::s_emulatedFrameCount{ 0 };
std::atomic<double> RetroCore::s_targetFps{ 60.0 };
std::atomic<unsigned> RetroCore::s_latestW{ 0 };
std::atomic<unsigned> RetroCore::s_latestH{ 0 };

std::atomic<bool> RetroCore::s_keyboardState[RETROK_LAST] = {};
std::atomic<retro_keyboard_event_t> RetroCore::s_keyboardCallback{ nullptr };
retro_log_printf_t RetroCore::s_logCallback = nullptr;
std::atomic<bool> RetroCore::s_joypadState[16] = {};
std::atomic<int16_t> RetroCore::s_analogState[4] = {};
std::atomic<int> RetroCore::s_mouseRelX{ 0 };
std::atomic<int> RetroCore::s_mouseRelY{ 0 };
std::atomic<int> RetroCore::s_mouseWheel{ 0 };
std::atomic<int> RetroCore::s_frameMouseX{ 0 };
std::atomic<int> RetroCore::s_frameMouseY{ 0 };
std::atomic<int> RetroCore::s_frameMouseWheel{ 0 };
#ifdef MOUSE_SUPPORT
std::atomic<bool> RetroCore::s_mouseBtnLeft{ false };
std::atomic<bool> RetroCore::s_mouseBtnRight{ false };
std::atomic<bool> RetroCore::s_mouseBtnMiddle{ false };
#endif
std::atomic<float> RetroCore::s_ptrX{ 0.0f };
std::atomic<float> RetroCore::s_ptrY{ 0.0f };
std::atomic<bool> RetroCore::s_ptrDown{ false };

std::mutex RetroCore::s_optionMutex;
std::map<std::string, std::string> RetroCore::s_optionValues;
bool RetroCore::s_optionValuesChanged = false;

std::mutex RetroCore::s_cmdMutex;
std::condition_variable RetroCore::s_cmdCv;
std::deque<RetroCore::Command> RetroCore::s_cmdQueue;

RetroCore::FrameSlot RetroCore::s_frameSlots[RetroCore::FRAME_SLOTS] = {};
std::atomic<uint8_t> RetroCore::s_frameState[RetroCore::FRAME_SLOTS] = { 0, 0, 0 };
std::atomic<uint64_t> RetroCore::s_frameSeq[RetroCore::FRAME_SLOTS] = { 0, 0, 0 };
std::atomic<int> RetroCore::s_readSlot{ -1 };

// Seq of the last frame the UI actually presented. AcquireFrame only returns
// frames newer than this, so when the producer runs slower than the consumer
// (game < UI presentation rate) the screen never jumps backwards through
// stale published frames ("moves forward, then returns" blink).
static std::atomic<uint64_t> s_lastPresentedSeq{ 0 };

// Lock-free emulation perf ring (written on emulation thread, read by ProbeServer).
static RetroCore::EmuFrameSample s_perfRing[RetroCore::PERF_HISTORY_SIZE] = {};
static std::atomic<uint64_t> s_perfWriteIdx{ 0 };
static std::atomic<uint64_t> s_paceBehindCount{ 0 };
static std::atomic<uint64_t> s_videoDroppedFrames{ 0 };
static std::atomic<double>   s_emuFpsMeasured{ 0.0 };
static float   s_curFrameRunMs = 0.0f;
static float   s_curFrameAudioMs = 0.0f;
static float   s_curFrameVideoMs = 0.0f;
static uint32_t s_curFrameAudioFrames = 0;
static uint8_t s_curFrameDropped = 0;
static std::atomic<bool> s_resetPacer{ true };
static LARGE_INTEGER s_qpcFreqCore = {};

static double QpcToMs(LONGLONG delta)
{
    if (s_qpcFreqCore.QuadPart == 0)
        QueryPerformanceFrequency(&s_qpcFreqCore);
    return (double)delta * 1000.0 / (double)s_qpcFreqCore.QuadPart;
}

std::atomic<bool> RetroCore::s_vsyncEnabled{ false };
std::atomic<float> RetroCore::s_displayRefreshRate{ 60.0f };
XAudio2Output* RetroCore::s_audioOutput = nullptr;

extern "C" int DBPS_GetCyclesMax();

int RetroCore::GetCyclesMax()
{
    return DBPS_GetCyclesMax();
}

extern const char* DBP_CPU_GetDecoderName();

const char* RetroCore::GetCpuDecoderName()
{
    return DBP_CPU_GetDecoderName();
}

static const char* OVERRIDE_MENU_TIME = "-1";

RetroCore::RetroCore() {}
RetroCore::~RetroCore() { Shutdown(); }

static bool retro_env_wrap(unsigned cmd, void* data)
{
    return RetroCore::retro_env(cmd, data) != 0;
}

bool RetroCore::Init()
{
    if (m_threadStarted.exchange(true))
        return true;

    s_stopRequested.store(false);
    m_emuThread = std::thread(&RetroCore::EmulationThreadMain, this);
    return true;
}

bool RetroCore::InitCore()
{
    spdlog::debug("[RetroCore] InitCore enter, calling retro_set_* + retro_init");

    retro_set_environment(retro_env_wrap);
    retro_set_video_refresh(&RetroCore::retro_video);
    retro_set_audio_sample_batch(&RetroCore::retro_audio);
    retro_set_input_poll(&RetroCore::retro_input_poll);
    retro_set_input_state(&RetroCore::retro_input_state);

    retro_init();

    // Apply theme colors from settings to PUREMENU statics
    SettingsManager::ApplyThemeToPUREMENU();

    spdlog::debug("[RetroCore] InitCore exit OK");
    return true;
}

// RetroArch-style frame pacer for the emulation thread. RetroArch's runloop
// is single-threaded: Present(vsync) blocks the loop at the display rate,
// GET_THROTTLE_STATE reports that rate, and the core generates exactly
// sample_rate/rate samples per frame — matching the 48 kHz device, so the
// audio ring stays balanced and never bangs (see XAudio2Output.h). Our
// emulation runs on its own thread, so we reproduce the same cadence with a
// QPC accumulator.
//
// Rate = the core's own fps (RetroArch audio-sync model, runloop.c:8037):
// the emulation runs at 100% game speed regardless of display refresh. A 60Hz
// display simply presents the newest frame from the video ring (dup/skip),
// exactly like RetroArch. Self-consistency: the core generates
// sample_rate/rate samples per frame → ring stays balanced. Pacing at the
// display refresh instead would force the game to display_refresh/core_fps
// speed (85.6% on a 60Hz display) and trip the core's internal frame-skip.
//
// The wait uses a high-resolution waitable timer
// (CREATE_WAITABLE_TIMER_HIGH_RESOLUTION) because timeBeginPeriod() is not
// available to UWP apps and plain Sleep() granularity is ~15.6ms — too
// coarse for 60/70Hz pacing.
float RetroCore::PaceFrame(bool& outBehind)
{
    outBehind = false;
    static HANDLE s_timer = [] {
        return CreateWaitableTimerExW(nullptr, nullptr,
            CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    }();
    static LARGE_INTEGER s_freq{};
    static double s_nextTick = 0.0;
    static bool s_inited = false;

    double rate = s_targetFps.load();
    if (!(rate > 1.0))
        rate = 60.0;

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);

    if (!s_inited || s_resetPacer.exchange(false, std::memory_order_relaxed))
    {
        if (!s_inited)
        {
            QueryPerformanceFrequency(&s_freq);
            s_inited = true;
        }
        s_nextTick = (double)now.QuadPart;
        return 0.0f; // start/restart cadence now (no delay on load/resume)
    }

    // Dynamic rate control (RetroArch-style closed-loop ring centering):
    // Keeps XAudio2 ring centered around TARGET_FRAMES (~32ms) so QPC-vs-DAC
    // clock drift never pins the ring against the blocking ceiling and startup
    // or post-stall recovery refills the ring in 1-2 frames without starving.
    double periodScale = 1.0;
    if (s_curFrameAudioFrames >= 256 && s_audioOutput &&
        s_audioOutput->IsReady() && s_audioOutput->IsStarted())
    {
        uint32_t queued = s_audioOutput->GetQueuedFrames();
        if (queued < XAudio2Output::LOW_WATER_FRAMES)
        {
            // Fast-refill cushion (2x cadence for 1-2 frames) right after
            // cold start, Flush(), or a loading stall so sub-buffers don't
            // drain to 0 before the next frame arrives.
            periodScale = 0.5;
        }
        else
        {
            double target = (double)XAudio2Output::TARGET_FRAMES;
            double err = ((double)queued - target) / target;
            if (err > 1.0) err = 1.0;
            else if (err < -1.0) err = -1.0;
            // Max ±0.5% period nudge: imperceptible, zero pitch shift, locks
            // QPC pacing onto the exact hardware 48kHz DAC clock.
            periodScale = 1.0 + err * 0.005;
        }
    }

    double period = ((double)s_freq.QuadPart / rate) * periodScale;
    s_nextTick += period;

    if (s_nextTick <= (double)now.QuadPart)
    {
        // Behind schedule (heavy frame): anchor cadence to now (NOT now+period,
        // because the next frame's PaceFrame adds period — adding it here too
        // caused a double-period sleep that starved the audio ring).
        s_nextTick = (double)now.QuadPart;
        outBehind = true;
        s_paceBehindCount.fetch_add(1, std::memory_order_relaxed);
        return 0.0f;
    }

    long long waitUs = (long long)((s_nextTick - (double)now.QuadPart) * 1000000.0 / (double)s_freq.QuadPart);
    if (waitUs <= 0 || !s_timer)
        return 0.0f;

    // Negative 100ns units = relative wait from now.
    LARGE_INTEGER due;
    due.QuadPart = -waitUs * 10;
    if (SetWaitableTimer(s_timer, &due, 0, nullptr, nullptr, FALSE))
    {
        WaitForSingleObject(s_timer, INFINITE);
        LARGE_INTEGER after;
        QueryPerformanceCounter(&after);
        return (float)((double)(after.QuadPart - now.QuadPart) * 1000.0 / (double)s_freq.QuadPart);
    }
    return 0.0f;
}

void RetroCore::EmulationThreadMain()
{
    spdlog::info("[RetroCore] emulation thread started");

    s_initialized.store(InitCore());
    if (!s_initialized.load())
    {
        spdlog::error("[RetroCore] InitCore FAILED on emulation thread");
        return;
    }

    while (!s_stopRequested.load())
    {
        bool didWork = ProcessCommands();
        if (s_stopRequested.load())
            break;

        if (s_loaded.load())
        {
            if (s_paused.load())
            {
                Sleep(2);
            }
            else
            {
                RunFrame();
                SetOSDActive(g_dbp_osd_active);

                // Core requested shutdown (RETRO_ENVIRONMENT_SHUTDOWN).
                if (s_shutdownRequested.exchange(false))
                {
                    spdlog::info("[RetroCore] core requested SHUTDOWN — unloading game");
                    UnloadGameInternal();
                    SetOSDActive(false);
                    s_emuUnloaded.store(true);
                }
                else
                {
                    // RetroArch-style frame pacing after the frame, before the
                    // next retro_run. The audio ring is now a follower — this
                    // QPC timer IS the frame clock.
                    bool behind = false;
                    float waitMs = PaceFrame(behind);

                    uint64_t idx = s_perfWriteIdx.load(std::memory_order_relaxed);
                    auto& sample = s_perfRing[idx % PERF_HISTORY_SIZE];
                    sample.run_ms = s_curFrameRunMs;
                    sample.audio_ms = s_curFrameAudioMs;
                    sample.video_ms = s_curFrameVideoMs;
                    sample.pace_wait_ms = waitMs;
                    sample.behind = behind ? 1 : 0;
                    sample.dropped = s_curFrameDropped;
                    s_perfWriteIdx.store(idx + 1, std::memory_order_release);
                }
            }
        }
        else if (!didWork)
        {
            // No game loaded: idle until a command arrives (or stop).
            std::unique_lock<std::mutex> lk(s_cmdMutex);
            s_cmdCv.wait_for(lk, std::chrono::milliseconds(50),
                [this] { return s_stopRequested.load() || !s_cmdQueue.empty(); });
        }
    }

    if (s_loaded.load())
        UnloadGameInternal();
    if (s_initialized.load())
    {
        spdlog::info("[RetroCore] retro_deinit");
        retro_deinit();
        s_initialized.store(false);
    }
    spdlog::info("[RetroCore] emulation thread exiting");
}

void RetroCore::EnqueueCommand(Command cmd)
{
    {
        std::lock_guard<std::mutex> lk(s_cmdMutex);
        s_cmdQueue.push_back(std::move(cmd));
    }
    s_cmdCv.notify_one();
}

bool RetroCore::ProcessCommands()
{
    bool handled = false;
    std::deque<Command> batch;
    {
        std::lock_guard<std::mutex> lk(s_cmdMutex);
        batch.swap(s_cmdQueue);
    }

    for (auto& cmd : batch)
    {
        handled = true;
        switch (cmd.type)
        {
        case CoreCommand::LoadGame:
        {
            spdlog::info("[RetroCore] cmd: LoadGame");
            s_loadInProgress.store(true);
            bool ok = LoadGameInternal(cmd.path, cmd.romData);
            s_loadResult.store(ok ? 1 : 0);
            s_loadInProgress.store(false);
            break;
        }
        case CoreCommand::UnloadGame:
            spdlog::info("[RetroCore] cmd: UnloadGame");
            UnloadGameInternal();
            break;
        case CoreCommand::ToggleOSD:
            DBPS_ToggleOSD();
            break;
        case CoreCommand::Shutdown:
            s_stopRequested.store(true);
            break;
        }
    }
    return handled;
}

void RetroCore::LoadGame(const std::wstring& uwpPath, const std::vector<uint8_t>& romData)
{
    if (!m_threadStarted.load())
        Init();

    Command cmd;
    cmd.type = CoreCommand::LoadGame;
    cmd.path = uwpPath;
    cmd.romData = romData;
    EnqueueCommand(std::move(cmd));
}

void RetroCore::UnloadGame()
{
    if (!m_threadStarted.load())
        return;

    Command cmd;
    cmd.type = CoreCommand::UnloadGame;
    EnqueueCommand(std::move(cmd));
}

void RetroCore::Shutdown()
{
    if (m_threadJoined.exchange(true))
        return;

    if (m_threadStarted.load())
    {
        s_stopRequested.store(true);
        s_cmdCv.notify_all();
        if (m_emuThread.joinable())
            m_emuThread.join();
    }
}

void RetroCore::Pause()  { s_paused.store(true); }
void RetroCore::Resume() { s_resetPacer.store(true, std::memory_order_relaxed); s_paused.store(false); }

bool RetroCore::IsLoaded() const { return s_loaded.load(); }
bool RetroCore::IsInitialized() const { return s_initialized.load(); }

void RetroCore::ToggleOSD()
{
    if (!m_threadStarted.load())
        return;

    Command cmd;
    cmd.type = CoreCommand::ToggleOSD;
    EnqueueCommand(std::move(cmd));
}

bool RetroCore::LoadGameInternal(const std::wstring& uwpPath, const std::vector<uint8_t>& romData)
{
    spdlog::debug("[RetroCore] LoadGameInternal enter");
    if (!s_initialized.load())
    {
        OutputDebugStringA("[dosbox-uwp] LoadGameInternal FAILED: not initialized\n");
        return false;
    }

    int len = WideCharToMultiByte(CP_UTF8, 0, uwpPath.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0)
    {
        OutputDebugStringA("[dosbox-uwp] LoadGameInternal FAILED: WideCharToMultiByte len=0\n");
        return false;
    }
    std::string pathUtf8(len - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, uwpPath.c_str(), -1, &pathUtf8[0], len, nullptr, nullptr);
    spdlog::debug("[RetroCore] LoadGameInternal path='{}' data={} bytes", pathUtf8, romData.size());

    retro_game_info info = {};
    info.path = pathUtf8.c_str();
    info.data = romData.empty() ? nullptr : romData.data();
    info.size = romData.size();

    spdlog::debug("[RetroCore] retro_load_game call");
    if (!retro_load_game(&info))
    {
        spdlog::error("[RetroCore] retro_load_game FAILED");
        return false;
    }

    // Fetch AV info: populates core's internal av_info (fps, sample_rate)
    retro_system_av_info av = {};
    retro_get_system_av_info(&av);
    spdlog::debug("[RetroCore] av_info: {}x{} @ {:.2f}Hz, sample_rate={:.0f}",
        av.geometry.base_width, av.geometry.base_height,
        av.timing.fps, av.timing.sample_rate);
    if (av.timing.fps > 0)
        s_targetFps.store(av.timing.fps);

    s_resetPacer.store(true, std::memory_order_relaxed);
    s_loaded.store(true);
    s_lastPresentedSeq.store(0, std::memory_order_release);
    spdlog::debug("[RetroCore] retro_load_game SUCCESS");
    return true;
}

void RetroCore::UnloadGameInternal()
{
    if (!s_loaded.load())
    {
        s_shutdownRequested.store(false);
        return;
    }
    spdlog::debug("[RetroCore] UnloadGameInternal");
    s_resetPacer.store(true, std::memory_order_relaxed);
    s_loaded.store(false);
    s_lastPresentedSeq.store(0, std::memory_order_release);
    retro_unload_game();
    // Reset all per-game state so next load starts clean
    s_shutdownRequested.store(false);
    for (auto& k : s_keyboardState)
        k.store(false);
    for (auto& j : s_joypadState)
        j.store(false);
    {
        std::lock_guard<std::mutex> lk(s_optionMutex);
        s_optionValues.clear();
        s_optionValuesChanged = false;
    }
}

void RetroCore::RunFrame()
{
    if (!s_loaded.load())
        return;

    static int frameCount = 0;
    frameCount++;

    // Snapshot per-frame mouse deltas accumulated by the UI thread since the
    // last frame; the core reads these during retro_run via retro_input_state.
    s_frameMouseX.store(s_mouseRelX.exchange(0));
    s_frameMouseY.store(s_mouseRelY.exchange(0));
    s_frameMouseWheel.store(s_mouseWheel.exchange(0));

    s_curFrameAudioMs = 0.0f;
    s_curFrameVideoMs = 0.0f;
    s_curFrameAudioFrames = 0;
    s_curFrameDropped = 0;

    LARGE_INTEGER t1, t2;
    QueryPerformanceCounter(&t1);
    retro_run();
    QueryPerformanceCounter(&t2);

    s_curFrameRunMs = (float)QpcToMs(t2.QuadPart - t1.QuadPart);
    uint64_t totalFrames = s_emulatedFrameCount.fetch_add(1) + 1;

    // Rolling 1-second measured emulation FPS
    static LARGE_INTEGER s_fpsWinStart = {};
    static uint64_t s_fpsWinFrames = 0;
    if (s_fpsWinStart.QuadPart == 0)
    {
        s_fpsWinStart = t2;
        s_fpsWinFrames = totalFrames;
    }
    else
    {
        double elapsedMs = QpcToMs(t2.QuadPart - s_fpsWinStart.QuadPart);
        if (elapsedMs >= 1000.0)
        {
            double df = (double)(totalFrames - s_fpsWinFrames);
            s_emuFpsMeasured.store(df * 1000.0 / elapsedMs, std::memory_order_relaxed);
            s_fpsWinStart = t2;
            s_fpsWinFrames = totalFrames;
        }
    }

    if ((frameCount % 600) == 0)
    {
        spdlog::debug("[RetroCore] RunFrame #{} took {:.1f}ms", frameCount, s_curFrameRunMs);
    }
}

bool RetroCore::AcquireFrame(FrameView& out)
{
    // Pick the NEWEST published frame (highest seq) so the UI never displays
    // an older frame after a newer one (producer overwrites stale slots).
    // Additionally, only accept frames NEWER than the last presented one:
    // when the producer runs slower than the consumer, published slots hold
    // frames older than what is already on screen — presenting them would
    // make the picture move backwards. Returning false keeps the current
    // swap-chain content on screen until a genuinely newer frame arrives.
    int best = -1;
    uint64_t bestSeq = 0;
    uint64_t lastShown = s_lastPresentedSeq.load(std::memory_order_acquire);
    for (int i = 0; i < FRAME_SLOTS; i++)
    {
        if (s_frameState[i].load(std::memory_order_acquire) == 2)
        {
            uint64_t s = s_frameSeq[i].load(std::memory_order_acquire);
            if (s > lastShown && (best < 0 || s > bestSeq))
            {
                best = i;
                bestSeq = s;
            }
        }
    }
    if (best >= 0)
    {
        uint8_t expected = 2;
        if (s_frameState[best].compare_exchange_strong(expected, 3))
        {
            s_readSlot.store(best);
            s_lastPresentedSeq.store(bestSeq, std::memory_order_release);
            out.data = s_frameSlots[best].data.empty() ? nullptr : s_frameSlots[best].data.data();
            out.w = s_frameSlots[best].w;
            out.h = s_frameSlots[best].h;
            out.pitch = s_frameSlots[best].pitch;
            return out.data != nullptr;
        }
    }
    return false;
}

void RetroCore::ReleaseFrame()
{
    int i = s_readSlot.exchange(-1);
    if (i >= 0 && i < FRAME_SLOTS)
        s_frameState[i].store(0);
}

bool RetroCore::IsShutdownRequested() { return s_shutdownRequested.load(); }
bool RetroCore::ConsumeUnloadEvent() { return s_emuUnloaded.exchange(false); }
bool RetroCore::IsLoadInProgress() { return s_loadInProgress.load(); }
int RetroCore::ConsumeLoadResult() { return s_loadResult.exchange(-1); }
bool RetroCore::IsOSDActive() { return s_osdActive.load(); }
bool RetroCore::IsPaused() { return s_paused.load(); }
uint64_t RetroCore::GetEmulatedFrameCount() { return s_emulatedFrameCount.load(); }

RetroCore::EmuPerfSnapshot RetroCore::GetPerfSnapshot(size_t maxSamples)
{
    EmuPerfSnapshot snap{};
    snap.emu_fps = s_emuFpsMeasured.load(std::memory_order_relaxed);
    snap.target_fps = s_targetFps.load(std::memory_order_relaxed);
    snap.total_frames = s_emulatedFrameCount.load(std::memory_order_relaxed);
    snap.pace_behind_count = s_paceBehindCount.load(std::memory_order_relaxed);
    snap.video_dropped_frames = s_videoDroppedFrames.load(std::memory_order_relaxed);

    uint64_t written = s_perfWriteIdx.load(std::memory_order_acquire);
    size_t avail = (written < (uint64_t)PERF_HISTORY_SIZE) ? (size_t)written : (size_t)PERF_HISTORY_SIZE;
    if (maxSamples > 0 && avail > maxSamples)
        avail = maxSamples;
    snap.samples.resize(avail);
    uint64_t start = written - avail;
    for (size_t i = 0; i < avail; i++)
        snap.samples[i] = s_perfRing[(start + i) % PERF_HISTORY_SIZE];
    return snap;
}

void RetroCore::ResetPerfCounters()
{
    s_paceBehindCount.store(0, std::memory_order_relaxed);
    s_videoDroppedFrames.store(0, std::memory_order_relaxed);
    s_perfWriteIdx.store(0, std::memory_order_release);
}

std::map<std::string, std::string> RetroCore::GetOptionsSnapshot()
{
    std::lock_guard<std::mutex> lk(s_optionMutex);
    return s_optionValues;
}
double RetroCore::GetTargetFps() const { return s_targetFps.load(); }
unsigned RetroCore::GetFrameWidth() { return s_latestW.load(); }
unsigned RetroCore::GetFrameHeight() { return s_latestH.load(); }
void RetroCore::SetOSDActive(bool on) { s_osdActive.store(on); }

static void RETRO_CALLCONV uwp_log(enum retro_log_level level, const char* fmt, ...)
{
    char buf[512];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (n > 0)
    {
        size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
            buf[--len] = '\0';
    }
    spdlog::level::level_enum lv = spdlog::level::info;
    switch (level)
    {
    case RETRO_LOG_DEBUG: lv = spdlog::level::debug; break;
    case RETRO_LOG_INFO:  lv = spdlog::level::info;  break;
    case RETRO_LOG_WARN:  lv = spdlog::level::warn;  break;
    case RETRO_LOG_ERROR: lv = spdlog::level::err;   break;
    default: break;
    }
    spdlog::log(lv, "{}", buf);
}

void RetroCore::SetKeyState(unsigned key, bool down)
{
    if (key < RETROK_LAST)
    {
        s_keyboardState[key].store(down);
        auto cb = s_keyboardCallback.load();
        if (cb)
            cb(down, key, 0, 0);
    }
}

void RetroCore::SetJoypadButton(unsigned id, bool held)
{
    if (id < 16)
        s_joypadState[id].store(held);
}

void RetroCore::SetAnalogAxis(unsigned index, unsigned id, int16_t val)
{
    if (index < 2 && id < 2)
        s_analogState[index * 2 + id].store(val);
}

void RetroCore::SetMouseMove(int relX, int relY)
{
    s_mouseRelX.fetch_add(relX);
    s_mouseRelY.fetch_add(relY);
}

void RetroCore::SetPointer(float x, float y, bool down)
{
    s_ptrX.store(x);
    s_ptrY.store(y);
    s_ptrDown.store(down);
}

#ifdef MOUSE_SUPPORT
void RetroCore::SetMouseButton(unsigned btn, bool down)
{
    switch (btn)
    {
    case 1: s_mouseBtnLeft.store(down); break;
    case 2: s_mouseBtnRight.store(down); break;
    case 3: s_mouseBtnMiddle.store(down); break;
    }
}

void RetroCore::SetMouseWheel(int delta)
{
    s_mouseWheel.fetch_add(delta);
}

void RetroCore::GetPointer(short& mx, short& my)
{
    mx = (short)((s_ptrX.load() * 2.0f - 1.0f) * 0x7fff);
    my = (short)((s_ptrY.load() * 2.0f - 1.0f) * 0x7fff);
}
#endif

void RetroCore::SetOptionValue(const char* key, const char* value)
{
    if (key)
    {
        std::lock_guard<std::mutex> lk(s_optionMutex);
        s_optionValues[key] = (value ? value : "");
        s_optionValuesChanged = true;
    }
}

int RetroCore::retro_env(unsigned cmd, void* data)
{
    switch (cmd)
    {
    case RETRO_ENVIRONMENT_GET_VFS_INTERFACE:
    {
        auto* vfs_info = static_cast<retro_vfs_interface_info*>(data);
        vfs_info->required_interface_version = 3;
        vfs_info->iface = &uwp_vfs_iface;
        spdlog::debug("[RetroCore]   VFS interface provided (v3)");
        return 1;
    }
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    {
        static std::string sysDir;
        if (sysDir.empty())
        {
            auto localFolder = Windows::Storage::ApplicationData::Current->LocalFolder;
            auto path = localFolder->Path->Data();
            int len = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
            sysDir.resize(len);
            WideCharToMultiByte(CP_UTF8, 0, path, -1, &sysDir[0], len, nullptr, nullptr);
        }
        *static_cast<const char**>(data) = sysDir.c_str();
        spdlog::debug("[RetroCore]   SYSTEM_DIR={}", sysDir);
        return 1;
    }
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
    {
        static std::string saveDir;
        if (saveDir.empty())
        {
            auto localFolder = Windows::Storage::ApplicationData::Current->LocalFolder;
            auto path = localFolder->Path->Data();
            int len = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
            saveDir.resize(len);
            WideCharToMultiByte(CP_UTF8, 0, path, -1, &saveDir[0], len, nullptr, nullptr);
        }
        *static_cast<const char**>(data) = saveDir.c_str();
        spdlog::debug("[RetroCore]   SAVE_DIR={}", saveDir);
        return 1;
    }
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
    {
        auto fmt = *static_cast<retro_pixel_format*>(data);
        const char* fmtName = (fmt == RETRO_PIXEL_FORMAT_0RGB1555 ? "0RGB1555" :
            fmt == RETRO_PIXEL_FORMAT_XRGB8888 ? "XRGB8888" :
            fmt == RETRO_PIXEL_FORMAT_RGB565 ? "RGB565" : "UNKNOWN");
        spdlog::debug("[RetroCore]   SET_PIXEL_FORMAT={}({})", fmtName, (int)fmt);
        return 1;
    }
    case RETRO_ENVIRONMENT_SET_HW_RENDER:
    {
        spdlog::debug("[RetroCore]   SET_HW_RENDER=REJECTED (return 0)");
        return 0;
    }
    case RETRO_ENVIRONMENT_SET_MESSAGE_EXT:
    {
        auto* msg = static_cast<const retro_message_ext*>(data);
        OutputDebugStringA("[dosbox-pure] ");
        OutputDebugStringA(msg->msg);
        OutputDebugStringA("\n");
        return 1;
    }
    case RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK:
    {
        auto* cb = static_cast<const retro_keyboard_callback*>(data);
        s_keyboardCallback.store(cb ? cb->callback : nullptr);
        spdlog::debug("[RetroCore]   SET_KEYBOARD_CALLBACK: stored");
        return 1;
    }
    case RETRO_ENVIRONMENT_GET_THROTTLE_STATE:
    {
        auto* state = static_cast<retro_throttle_state*>(data);
        double core = s_targetFps.load();
        if (!(core > 1.0))
            core = 60.0;
        // Self-consistent with PaceFrame(): emulation runs on its own thread at
        // the core's native fps (e.g. 70.09Hz) regardless of display refresh.
        // Reporting display refresh (60Hz) here while PaceFrame() runs at 70Hz
        // makes the core emit 48000/60=800 samples/frame at 70Hz, overflowing
        // the 48ms XAudio2 ring every ~7 frames and stalling ~29ms (capping
        // effective speed to 60fps / 85.6%).
        state->mode = RETRO_THROTTLE_NONE;
        state->rate = (float)core;
        return 1;
    }
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
    {
        auto* cb = static_cast<retro_log_callback*>(data);
        cb->log = uwp_log;
        spdlog::debug("[RetroCore]   GET_LOG_INTERFACE: log callback provided");
        return 1;
    }
    case RETRO_ENVIRONMENT_SHUTDOWN:
        OutputDebugStringA("[dosbox-pure] SHUTDOWN requested\n");
        s_shutdownRequested.store(true);
        return 1;
    case RETRO_ENVIRONMENT_SET_VARIABLE:
    {
        auto* var = static_cast<const retro_variable*>(data);
        if (var && var->key)
        {
            const char* val = var->value ? var->value : "(default)";
            spdlog::debug("[RetroCore]   SET_VARIABLE: {} = {}", var->key, val);
            {
                std::lock_guard<std::mutex> lk(s_optionMutex);
                s_optionValues[var->key] = (var->value ? var->value : "");
                s_optionValuesChanged = true;
            }
            return 1;
        }
        return 0;
    }
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
        return 1;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
        return 1;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
        return 1;
    case RETRO_ENVIRONMENT_GET_VARIABLE:
    {
        auto* var = static_cast<retro_variable*>(data);
        if (var && var->key)
        {
            if (!strcmp(var->key, "dosbox_pure_menu_time"))
            {
                var->value = OVERRIDE_MENU_TIME;
                return 1;
            }

            std::lock_guard<std::mutex> lk(s_optionMutex);
            auto it = s_optionValues.find(var->key);
            if (it != s_optionValues.end())
            {
                if (!it->second.empty())
                {
                    var->value = it->second.c_str();
                    return 1;
                }
                // Empty value means "use default" — fall through to return 0
            }
        }
        return 0;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
    {
        bool* changed = static_cast<bool*>(data);
        if (changed)
        {
            std::lock_guard<std::mutex> lk(s_optionMutex);
            *changed = s_optionValuesChanged;
            s_optionValuesChanged = false;
        }
        return 1;
    }
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
    {
        auto* av = static_cast<const retro_system_av_info*>(data);
        if (av && av->timing.fps > 0)
            s_targetFps.store(av->timing.fps);
        spdlog::debug("[RetroCore]   SET_SYSTEM_AV_INFO: {}x{} @ {:.2f}Hz sample_rate={:.0f}",
            av->geometry.base_width, av->geometry.base_height,
            av->timing.fps, av->timing.sample_rate);
        return 1;
    }
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
    {
        auto* geom = static_cast<const retro_game_geometry*>(data);
        spdlog::debug("[RetroCore]   SET_GEOMETRY: {}x{} aspect={:.2f}",
            geom->base_width, geom->base_height, geom->aspect_ratio);
        return 1;
    }
    default:
        return 0;
    }
}

static int g_videoFrameCount = 0;
static uint64_t g_frameSeqCounter = 0;

void RetroCore::retro_video(const void* data, unsigned w, unsigned h, size_t pitch)
{
    if (!data || w == 0 || h == 0 || pitch == 0)
    {
        static int rejectCount = 0;
        rejectCount++;
        if ((rejectCount % 600) == 0)
        {
            char buf[128];
            sprintf_s(buf, "[dosbox-uwp] retro_video REJECTED #%d: data=%p w=%u h=%u pitch=%zu\n",
                rejectCount, data, w, h, pitch);
            OutputDebugStringA(buf);
        }
        return;
    }

    g_videoFrameCount++;

    // Log resolution changes
    {
        static unsigned prevW = 0, prevH = 0;
        if (w != prevW || h != prevH)
        {
            char buf[128];
            prevW = w; prevH = h;
            sprintf_s(buf, "[dosbox-uwp] retro_video RESOLUTION CHANGE: %ux%u (frame #%d)\n",
                w, h, g_videoFrameCount);
            OutputDebugStringA(buf);
        }
    }

    // 1) Prefer a free slot (state 0). 2) Otherwise overwrite the OLDEST
    // published slot (lowest seq) so the newest frame stays available.
    // Monotonic seq lets AcquireFrame pick the newest published frame.
    int target = -1;
    for (int i = 0; i < FRAME_SLOTS; i++)
    {
        uint8_t expected = 0;
        if (s_frameState[i].compare_exchange_strong(expected, 1))
        {
            target = i;
            break;
        }
    }
    if (target < 0)
    {
        uint64_t oldestSeq = UINT64_MAX;
        for (int i = 0; i < FRAME_SLOTS; i++)
        {
            if (s_frameState[i].load() == 2)
            {
                uint64_t s = s_frameSeq[i].load();
                if (s < oldestSeq)
                {
                    oldestSeq = s;
                    target = i;
                }
            }
        }
        if (target >= 0)
        {
            uint8_t expected = 2;
            if (!s_frameState[target].compare_exchange_strong(expected, 1))
                target = -1; // UI grabbed it between scan and claim — drop this frame
        }
    }
    if (target < 0)
    {
        s_videoDroppedFrames.fetch_add(1, std::memory_order_relaxed);
        s_curFrameDropped = 1;
        return; // all slots busy reading/writing — drop this frame
    }

    LARGE_INTEGER vt1, vt2;
    QueryPerformanceCounter(&vt1);

    unsigned bpp = (unsigned)(pitch / w);
    if (bpp == 0)
        bpp = 4;
    unsigned rowBytes = w * bpp;
    size_t needed = (size_t)rowBytes * h;

    auto& slot = s_frameSlots[target];
    if (slot.data.size() < needed)
        slot.data.resize(needed);

    const uint8_t* src = (const uint8_t*)data;
    uint8_t* dst = slot.data.data();
    if (pitch == rowBytes)
        memcpy(dst, src, needed);
    else
    {
        for (unsigned y = 0; y < h; y++)
            memcpy(dst + (size_t)y * rowBytes, src + (size_t)y * pitch, rowBytes);
    }

    slot.w = w;
    slot.h = h;
    slot.pitch = rowBytes;
    s_latestW.store(w);
    s_latestH.store(h);
    s_frameSeq[target].store(++g_frameSeqCounter, std::memory_order_release);
    s_frameState[target].store(2, std::memory_order_release);

    QueryPerformanceCounter(&vt2);
    s_curFrameVideoMs += (float)QpcToMs(vt2.QuadPart - vt1.QuadPart);
}

void RetroCore::SetAudioOutput(XAudio2Output* output)
{
    s_audioOutput = output;
}

size_t RetroCore::retro_audio(const int16_t* data, size_t frames)
{
    s_curFrameAudioFrames += (uint32_t)frames;
    if (s_audioOutput)
    {
        LARGE_INTEGER at1, at2;
        QueryPerformanceCounter(&at1);
        s_audioOutput->Write(data, (uint32_t)frames);
        QueryPerformanceCounter(&at2);
        s_curFrameAudioMs += (float)QpcToMs(at2.QuadPart - at1.QuadPart);
    }
    return frames;
}

void RetroCore::retro_input_poll(void)
{
}

int16_t RetroCore::retro_input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
    if (port != 0) return 0;

    if (device == RETRO_DEVICE_KEYBOARD)
    {
        return (id < RETROK_LAST && s_keyboardState[id].load()) ? 1 : 0;
    }

    // WARNING: RETROK values (0-323) numerically overlap JOYPAD button IDs (0-15).
    // Previously this branch read from s_keyboardState, causing keyboard presses
    // to leak into JOYPAD queries. E.g. RETROK_RETURN=13 == RETRO_DEVICE_ID_JOYPAD_R2,
    // so Enter also registered as R2, which dosbox-pure maps to KBD_4 ("4").
    // Fixed by using a separate s_joypadState[] array — populated from physical
    // gamepad state in dosbox_uwpMain::Update().
    if (device == RETRO_DEVICE_JOYPAD)
    {
        if (id < 16 && s_joypadState[id].load())
            return 1;
        return 0;
    }

    if (device == RETRO_DEVICE_ANALOG)
    {
        if (index < 2 && id < 2)
            return s_analogState[index * 2 + id].load();
        return 0;
    }

    if (device == RETRO_DEVICE_MOUSE)
    {
        switch (id)
        {
        case RETRO_DEVICE_ID_MOUSE_X: return (int16_t)s_frameMouseX.load();
        case RETRO_DEVICE_ID_MOUSE_Y: return (int16_t)s_frameMouseY.load();
#ifdef MOUSE_SUPPORT
        case RETRO_DEVICE_ID_MOUSE_LEFT: return s_mouseBtnLeft.load() ? 1 : 0;
        case RETRO_DEVICE_ID_MOUSE_RIGHT: return s_mouseBtnRight.load() ? 1 : 0;
        case RETRO_DEVICE_ID_MOUSE_MIDDLE: return s_mouseBtnMiddle.load() ? 1 : 0;
        case RETRO_DEVICE_ID_MOUSE_WHEELUP: return (s_frameMouseWheel.load() > 0) ? 1 : 0;
        case RETRO_DEVICE_ID_MOUSE_WHEELDOWN: return (s_frameMouseWheel.load() < 0) ? 1 : 0;
#else
        case RETRO_DEVICE_ID_MOUSE_LEFT: return 0;
        case RETRO_DEVICE_ID_MOUSE_RIGHT: return 0;
#endif
        default: return 0;
        }
    }

    if (device == RETRO_DEVICE_POINTER)
    {
        switch (id)
        {
        case RETRO_DEVICE_ID_POINTER_X: return (int16_t)((s_ptrX.load() * 2.0f - 1.0f) * 0x7fff);
        case RETRO_DEVICE_ID_POINTER_Y: return (int16_t)((s_ptrY.load() * 2.0f - 1.0f) * 0x7fff);
        case RETRO_DEVICE_ID_POINTER_PRESSED: return s_ptrDown.load() ? 1 : 0;
        default: return 0;
        }
    }

    return 0;
}
