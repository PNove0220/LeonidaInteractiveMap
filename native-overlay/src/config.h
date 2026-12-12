#pragma once
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_set>
#include "coords.h"

namespace lmap {

enum class MapSource : int {
    Gamersky = 0,  // 游民星空 中文
    MapGenie = 1,  // MapGenie EN
    Both     = 2,  // 双源合并
};

enum class UiLanguage : int {
    Zh = 0,  // 简体中文
    En = 1,  // English
};

inline UiLanguage detectSystemUiLanguage() {
    LANGID lang = GetUserDefaultUILanguage();
    return (PRIMARYLANGID(lang) == LANG_CHINESE) ? UiLanguage::Zh : UiLanguage::En;
}

struct Config {
    // Keyboard-only hotkeys (no gamepad bindings)
    UINT menuKey          = 'N';     // Open/close Control Menu
    UINT overlayToggleKey = 'O';     // Show/hide markers on native game map
    UINT quickCollectKey  = 'C';     // Toggle collected on hovered marker (on native map)
    UINT quickTeleportKey = 'G';     // Teleport to hovered marker (on native map)
    std::string menuKeyName          = "N";
    std::string overlayToggleKeyName = "O";
    std::string quickCollectKeyName  = "C";
    std::string quickTeleportKeyName = "G";

    // Overlay display & motion-sync settings
    UiLanguage uiLanguage  = detectSystemUiLanguage();
    MapSource source       = (detectSystemUiLanguage() == UiLanguage::En) ? MapSource::MapGenie : MapSource::Gamersky;
    bool overlayEnabled    = true;
    bool showDetailOnHover = true;
    bool hideCollected     = false;
    bool showNearbyHud     = false;
    bool showMapBanner     = true;
    float iconScale        = 1.0f;
    float overlayOpacity   = 0.94f;
    float menuOpacity      = 0.94f;
    int syncDelayMs        = 40;     // Pipeline latency compensation in ms (-50..150, live-tunable via '[' / ']')
    double offsetWx        = 0.0;
    double offsetWy        = 0.0;

    Calibration cal;

    void parseKeys();
    bool load(const std::filesystem::path& iniPath);
    bool save(const std::filesystem::path& iniPath) const;

    static UINT parseKeyName(const std::string& name, UINT fallback);
};

struct ProgressStore {
    std::unordered_set<std::string> collected;

    bool isCollected(const std::string& key) const {
        return collected.find(key) != collected.end();
    }

    bool toggle(const std::string& key) {
        auto it = collected.find(key);
        if (it != collected.end()) {
            collected.erase(it);
            return false;
        }
        collected.insert(key);
        return true;
    }

    bool load(const std::filesystem::path& jsonPath);
    bool save(const std::filesystem::path& jsonPath) const;
};

}  // namespace lmap
