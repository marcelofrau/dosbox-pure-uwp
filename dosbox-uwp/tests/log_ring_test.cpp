#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "../LogHelper.h"

#include <cassert>
#include <cstdio>
#include <memory>

#ifdef NDEBUG
#error This test requires assertions to be enabled.
#endif

int main()
{
    auto sink = std::make_shared<LogRingSink>(4);
    auto logger = std::make_shared<spdlog::logger>("test_ring", sink);
    logger->set_level(spdlog::level::trace);

    assert(sink->Count() == 0);
    logger->debug("boot line 1");
    logger->info("audio started\r\n");
    logger->warn("audio underrun 1");
    logger->error("disk read error");
    assert(sink->Count() == 4);

    // FIFO eviction at maxEntries = 4
    logger->info("audio recovered");
    assert(sink->Count() == 4);

    auto all = sink->Snapshot(0, 0, "");
    assert(all.size() == 4);
    assert(all[0].message == "audio started"); // trailing \r\n stripped; "boot line 1" evicted
    assert(all[3].message == "audio recovered");

    // Level filtering (warn = 3 -> warn + error)
    auto warns = sink->Snapshot(0, static_cast<int>(spdlog::level::warn), "");
    assert(warns.size() == 2);
    assert(warns[0].message == "audio underrun 1");
    assert(warns[1].message == "disk read error");

    // Substring filter + tail maxCount slicing
    auto audio = sink->Snapshot(2, 0, "audio");
    assert(audio.size() == 2);
    assert(audio[0].message == "audio underrun 1");
    assert(audio[1].message == "audio recovered");

    // Clear returns previous count
    assert(sink->Clear() == 4);
    assert(sink->Count() == 0);
    assert(sink->Snapshot(10, 0, "").empty());

    std::puts("PASS: dosbox log_ring");
    return 0;
}
