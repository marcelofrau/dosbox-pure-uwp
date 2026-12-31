#include "../ProtocolParse.h"

#include <cassert>
#include <cstdio>

#ifdef NDEBUG
#error This test requires assertions to be enabled.
#endif

int main()
{
    using namespace dosbox_uwp;

    // Standard LaunchPass / RetroPass / ES-DE formats
    assert(ParseProtocolCmdW(LR"(dosboxpure.exe "E:\Games\DOS\DOOM.zip")") == LR"(E:\Games\DOS\DOOM.zip)");
    assert(ParseProtocolCmdW(LR"(DOSBOX-PURE.EXE "D:\DOS\Duke Nukem 3D.dosz")") == LR"(D:\DOS\Duke Nukem 3D.dosz)");
    assert(ParseProtocolCmdW(LR"(dosboxpure "E:\DOS\keen4.zip")") == LR"(E:\DOS\keen4.zip)");
    assert(ParseProtocolCmdW(LR"(dosbox-pure "E:\DOS\xargon.zip")") == LR"(E:\DOS\xargon.zip)");
    assert(ParseProtocolCmdW(LR"(dosbox "E:\DOS\wolf3d.zip")") == LR"(E:\DOS\wolf3d.zip)");

    // Flags and explicit exec options
    assert(ParseProtocolCmdW(LR"(dosboxpure.exe --fullscreen "E:\DOS\Quake.iso")") == LR"(E:\DOS\Quake.iso)");
    assert(ParseProtocolCmdW(LR"(dosboxpure.exe -e "E:\DOS\Prince of Persia.zip")") == LR"(E:\DOS\Prince of Persia.zip)");
    assert(ParseProtocolCmdW(LR"(dosboxpure.exe --exec=E:\DOS\BLOOD.cue)") == LR"(E:\DOS\BLOOD.cue)");
    assert(ParseProtocolCmdW(LR"(dosboxpure.exe -- -odd-game.zip)") == LR"(-odd-game.zip)");

    // Direct / unquoted paths
    assert(ParseProtocolCmdW(LR"("E:\DOS\SimCity 2000.zip")") == LR"(E:\DOS\SimCity 2000.zip)");
    assert(ParseProtocolCmdW(LR"(E:\DOS\doom.zip)") == LR"(E:\DOS\doom.zip)");
    assert(ParseProtocolCmdW(LR"(dosboxpure.exe E:\DOS\Commander Keen 4.zip)") == LR"(E:\DOS\Commander Keen 4.zip)");

    // UTF-8 conversion
    assert(WideToUtf8Simple(L"") == "");
    assert(WideToUtf8Simple(L"Caf\u00E9") == "Caf\xC3\xA9");

    // Empty / invalid inputs
    assert(ParseProtocolCmdW(L"").empty());
    assert(ParseProtocolCmdW(L"   ").empty());
    assert(ParseProtocolCmdW(L"dosboxpure.exe").empty());
    assert(ParseProtocolCmdW(L"dosboxpure.exe --fullscreen -e").empty());
    assert(ParseProtocolCmdW(std::wstring_view(L"dosboxpure.exe \"a\0b\"", 20)).empty());

    // launchOnExit validation
    assert(IsValidLaunchUriW(L"LaunchPass:"));
    assert(IsValidLaunchUriW(L"retropass:"));
    assert(IsValidLaunchUriW(L"es-de.app+1://return"));
    assert(!IsValidLaunchUriW(L""));
    assert(!IsValidLaunchUriW(L"LaunchPass"));
    assert(!IsValidLaunchUriW(L":bad"));
    assert(!IsValidLaunchUriW(L"1bad:"));
    assert(!IsValidLaunchUriW(L"bad_scheme:"));
    assert(!IsValidLaunchUriW(L"bad uri:"));
    assert(!IsValidLaunchUriW(L"bad:\t"));

    std::puts("PASS: dosbox protocol");
    return 0;
}
