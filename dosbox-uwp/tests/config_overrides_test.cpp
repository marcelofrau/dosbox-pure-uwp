#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cassert>
#include <cstdio>
#include <string>

#ifdef NDEBUG
#error This test requires assertions to be enabled.
#endif

// Compiled without MOUSE_SUPPORT so DBPS_ApplyConfigOverrides exercises its JSON parser purely.
bool DBPS_ApplyConfigOverrides(const std::string& json);

int main()
{
    // Valid JSON overrides with strings, escapes, numbers, booleans, whitespace
    assert(DBPS_ApplyConfigOverrides(R"({ "dosbox_pure_cycles": "max", "dosbox_pure_memory_size": 32, "dosbox_pure_force60fps": true })"));
    assert(DBPS_ApplyConfigOverrides(R"({"escaped": "a\"b\\c"})"));

    // Empty object applies 0 entries
    assert(!DBPS_ApplyConfigOverrides("{}"));
    assert(!DBPS_ApplyConfigOverrides("   {   }  "));

    // Malformed / non-object JSON rejected
    assert(!DBPS_ApplyConfigOverrides(""));
    assert(!DBPS_ApplyConfigOverrides("not json"));
    assert(!DBPS_ApplyConfigOverrides("[]"));

    std::puts("PASS: dosbox config_overrides");
    return 0;
}
