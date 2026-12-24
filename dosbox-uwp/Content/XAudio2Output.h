#pragma once

#include <atomic>
#include <cstdint>
#include <cstddef>
#include <mutex>
#include <windows.h>

struct IXAudio2;
struct IXAudio2MasteringVoice;
struct IXAudio2SourceVoice;

namespace dosbox_uwp
{
    // RetroArch xaudio.c model: fixed ring of MAX_BUFFERS sub-buffers,
    // voice starts at init, OnBufferEnd decrements the submitted counter
    // and signals the event.
    //
    // The ring is a pure FOLLOWING buffer, NOT the frame clock. Our emulation
    // thread paces frames with a QPC accumulator (PaceFrame in RetroCore.cpp)
    // plus gentle ±0.5% dynamic rate control that centers the ring around
    // TARGET_FRAMES (~32ms) to absorb QPC-vs-DAC clock drift without ever
    // hitting the blocking ceiling or starving into underrun.
    //
    // Ring geometry: 8 x 8ms = 64ms total (7 x 8ms = 56ms usable before
    // SubmitFullBuffer blocks). Midpoint target = 4 x 8ms = 32ms (~24ms
    // headroom before blocking, ~32ms cushion before underrun).
    class XAudio2Output
    {
    public:
        static const int MAX_BUFFERS = 8;
        static const int MAX_BUFFERS_MASK = MAX_BUFFERS - 1;
        static const uint32_t SAMPLE_RATE = 48000;
        static const uint32_t LATENCY_MS = 8;
        static const uint32_t SUBBUF_FRAMES = (LATENCY_MS * SAMPLE_RATE) / 1000; // 384
        static const uint32_t SUBBUF_BYTES = SUBBUF_FRAMES * 4; // stereo int16
        static const uint32_t TARGET_FRAMES = 4 * SUBBUF_FRAMES; // 1536 (32ms midpoint)
        static const uint32_t LOW_WATER_FRAMES = 3 * SUBBUF_FRAMES; // 1152 (24ms refill threshold)
        static const DWORD WRITE_TIMEOUT = 256; // ms, mirrors XAUDIO_TIMEOUT

        XAudio2Output();
        ~XAudio2Output();

        bool Initialize();
        // Blocking. Copies into the current sub-buffer; when it fills, waits
        // until fewer than MAX_BUFFERS-1 buffers are submitted, then submits.
        // Returns frames actually written (0..frames).
        uint32_t Write(const int16_t* data, uint32_t frames);
        // Bytes available in the ring (xaudio2_write_available equivalent).
        size_t write_avail();
        // Drop all queued audio (game switch). Voice state preserved; the
        // next Write() auto-starts it if stopped.
        void Flush();
        void Start();
        void Stop();
        bool IsReady() const { return m_initialized; }
        bool IsStarted() const { return m_started; }
        uint32_t GetQueuedFrames();
        long GetBuffers() { return InterlockedCompareExchange(&m_buffers, 0, 0); }
        long long GetTotalConsumed() { return InterlockedCompareExchange64(&m_totalConsumed, 0, 0); }
        long GetUnderruns() { return InterlockedCompareExchange(&m_underruns, 0, 0); }
        long GetOverruns() { return InterlockedCompareExchange(&m_overruns, 0, 0); }
        void ResetHealthCounters();

        // Called by the XAudio2 engine thread (OnBufferEnd).
        void OnBufferEnded();

    private:
        uint32_t GetSampleRate() const { return SAMPLE_RATE; }
        // Submits the full current sub-buffer, blocking for a free slot
        // (waits with the mutex released). False on timeout → caller drops.
        bool SubmitFullBuffer();

        IXAudio2* m_pXAudio2;
        IXAudio2MasteringVoice* m_pMasterVoice;
        IXAudio2SourceVoice* m_pSourceVoice;
        bool m_initialized;
        bool m_started;

        // Serializes producer (emulation thread Write) vs UI thread
        // (Flush/Stop/Start). The engine-thread callback (OnBufferEnded) and
        // lock-free GetQueuedFrames() only read/write atomics.
        std::mutex m_mutex;

        // Producer-only (emulator thread) except m_bufptr read atomically by
        // GetQueuedFrames() for zero-lock telemetry and DRC feedback.
        uint8_t* m_buf;            // SUBBUF_BYTES * MAX_BUFFERS
        std::atomic<unsigned> m_bufptr; // bytes filled into current sub-buffer
        unsigned m_writeBuffer;    // index of sub-buffer being filled

        // Touched by the XAudio2 engine thread (OnBufferEnd): decrements
        // m_buffers and signals m_hEvent. Producer reads/writes both.
        HANDLE m_hEvent;
        volatile long m_buffers;   // sub-buffers submitted, not yet ended
        long long m_totalConsumed;

        // Health counters for diagnostics (monotonic since Initialize/Flush/Reset).
        // m_underruns: device starved (ring empty while playback had already
        // consumed data). m_overruns: Write timed out in SubmitFullBuffer and
        // dropped audio. Both Interlocked, read from the UI/probe thread.
        volatile long m_underruns;
        volatile long m_overruns;
    };
}
