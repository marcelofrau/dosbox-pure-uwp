#include "../Content/FileBrowserHelpers.h"

#include <cassert>
#include <cstdio>

#ifdef NDEBUG
#error This test requires assertions to be enabled.
#endif

int main()
{
    using namespace dosbox_uwp::filebrowser_detail;

    // Supported DOS extensions (case-insensitive)
    for (const wchar_t* ok : {
             L"doom.zip", L"DOOM.ZIP", L"xargon.dosz", L"setup.EXE", L"command.com",
             L"autoexec.bat", L"quake.iso", L"disc.chd", L"disc.cue", L"floppy.img",
             L"boot.ima", L"win95.vhd", L"dosbox.conf" })
    {
        assert(HasSupportedExtension(ok));
    }
    for (const wchar_t* bad : { L"", L"README", L"save.sav", L"cover.png", L"rom.z64", L"zip" })
    {
        assert(!HasSupportedExtension(bad));
    }

    // EnsureTrailingSlash
    assert(EnsureTrailingSlash(L"") == L"");
    assert(EnsureTrailingSlash(L"E:\\DOS") == L"E:\\DOS\\");
    assert(EnsureTrailingSlash(L"E:\\DOS\\") == L"E:\\DOS\\");
    assert(EnsureTrailingSlash(L"E:/DOS/") == L"E:/DOS/");

    // ComputeParentPath
    assert(ComputeParentPath(L"") == L"");
    assert(ComputeParentPath(L"E:\\") == L"");
    assert(ComputeParentPath(L"E:") == L"");
    assert(ComputeParentPath(L"E:\\Games\\") == L"E:\\");
    assert(ComputeParentPath(L"E:\\Games\\DOS") == L"E:\\Games\\");
    assert(ComputeParentPath(L"E:\\Games\\DOS\\Doom\\") == L"E:\\Games\\DOS\\");
    assert(ComputeParentPath(L"E:/Games/DOS/") == L"E:/Games/");

    std::puts("PASS: dosbox file_browser");
    return 0;
}
