#include "../Content/SettingsManager.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#ifdef NDEBUG
#error This test requires assertions to be enabled.
#endif

namespace fs = std::filesystem;

static bool g_themeApplied = false;
static uint32_t g_lastBgPanel = 0;
void DBPS_SetMenuColorsFromTheme(const ThemeColors& t)
{
    g_themeApplied = true;
    g_lastBgPanel = t.bg_panel;
}

static std::map<std::string, std::string> g_collected;
static void CollectOption(const char* key, const char* value)
{
    g_collected[key] = value;
}

int main()
{
    fs::path dir = fs::temp_directory_path() / L"dosbox_pure_settings_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    std::string cfgPath = (dir / "dosbox-pure-settings.json").string();

    // 1. First run creates defaults file on disk
    SettingsManager::Initialize(cfgPath);
    assert(SettingsManager::IsLoaded());
    assert(fs::exists(cfgPath));
    assert(SettingsManager::GetOption("frontend_vsync") == "On");
    assert(SettingsManager::GetOption("dosbox_pure_menu_transparency") == "70");
    assert(SettingsManager::GetOption("missing_key", "fallback") == "fallback");
    assert(SettingsManager::GetOption("missing_key") == "");

    // 2. SetOption persists and ForEachOption enumerates
    SettingsManager::SetOption("dosbox_pure_cycles", "max");
    SettingsManager::SetOption("frontend_scaler", "Nearest");
    g_collected.clear();
    SettingsManager::ForEachOption(CollectOption);
    assert(g_collected["dosbox_pure_cycles"] == "max");
    assert(g_collected["frontend_scaler"] == "Nearest");

    // 3. Reload from JSON with comments (// and /* */ and slashes inside strings!) + hex theme colors
    {
        std::ofstream f(cfgPath, std::ios::trunc);
        f << "{\n"
          << "  // line comment\n"
          << "  \"version\": 1,\n"
          << "  /* block comment\n"
          << "     with * stars **/\n"
          << "  \"theme\": {\n"
          << "    \"bg_panel\": \"#112233\",\n"
          << "    \"frame\": \"#80445566\",\n"
          << "    \"title_bg\": \"0xFFAABBCC\",\n"
          << "    \"overlay_alpha\": \"0.75\"\n"
          << "  },\n"
          << "  \"core_options\": {\n"
          << "    \"frontend_startup_folder\": \"E://Games//DOS\",\n"
          << "    \"dosbox_pure_memory_size\": 32,\n"
          << "    \"dosbox_pure_cycles_scale\": 1.5\n"
          << "  }\n"
          << "}\n";
    }
    SettingsManager::Initialize(cfgPath);
    assert(SettingsManager::GetTheme().bg_panel == 0xFF112233u);
    assert(SettingsManager::GetTheme().frame == 0x80445566u);
    assert(SettingsManager::GetTheme().title_bg == 0xFFAABBCCu);
    assert(SettingsManager::GetTheme().overlay_alpha > 0.74f && SettingsManager::GetTheme().overlay_alpha < 0.76f);
    assert(SettingsManager::GetOption("frontend_startup_folder") == "E://Games//DOS");
    assert(SettingsManager::GetOption("dosbox_pure_memory_size") == "32");

    // ApplyThemeToPUREMENU forwards to bridge
    SettingsManager::ApplyThemeToPUREMENU();
    assert(g_themeApplied && g_lastBgPanel == 0xFF112233u);

    // 4. ResetSectionDefaults resets known keys to defaults and removes unknown keys
    SettingsManager::SetOption("custom_temp_key", "abc");
    SettingsManager::ResetSectionDefaults({ "dosbox_pure_memory_size", "frontend_scaler", "custom_temp_key" });
    assert(SettingsManager::GetOption("dosbox_pure_memory_size") == "16");
    assert(SettingsManager::GetOption("frontend_scaler") == "Bilinear");
    assert(SettingsManager::GetOption("custom_temp_key", "gone") == "gone");

    // 5. Version mismatch backs up old file and resets to defaults
    {
        std::ofstream f(cfgPath, std::ios::trunc);
        f << "{\"version\": 999, \"core_options\": {\"dosbox_pure_cycles\": \"99999\"}}";
    }
    SettingsManager::Initialize(cfgPath);
    assert(fs::exists(cfgPath + ".backup"));
    assert(SettingsManager::GetOption("dosbox_pure_cycles", "unset") == "unset");
    assert(SettingsManager::GetOption("frontend_vsync") == "On");

    // 6. History: dedup, newest-first order, cap at 10, persistence across reload, ClearHistory
    SettingsManager::ClearHistory();
    assert(SettingsManager::GetHistory().empty());
    for (int i = 0; i < 12; ++i)
    {
        SettingsManager::AddToHistory("game" + std::to_string(i) + ".zip", "E:\\DOS\\game" + std::to_string(i) + ".zip");
    }
    assert(SettingsManager::GetHistory().size() == 10);
    assert(SettingsManager::GetHistory().front().filename == "game11.zip");
    assert(SettingsManager::GetHistory().back().filename == "game2.zip");

    // Re-adding existing path moves it to front without duplicating
    SettingsManager::AddToHistory("game5.zip", "E:\\DOS\\game5.zip");
    assert(SettingsManager::GetHistory().size() == 10);
    assert(SettingsManager::GetHistory().front().filename == "game5.zip");

    // Reload preserves history from disk
    SettingsManager::Initialize(cfgPath);
    assert(SettingsManager::GetHistory().size() == 10);
    assert(SettingsManager::GetHistory().front().filename == "game5.zip");

    SettingsManager::ClearHistory();
    assert(SettingsManager::GetHistory().empty());

    fs::remove_all(dir, ec);
    std::puts("PASS: dosbox settings_manager");
    return 0;
}
