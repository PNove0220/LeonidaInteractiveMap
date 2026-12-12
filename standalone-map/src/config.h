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

enum class MapTheme : int {
    Night = 0,
    Day   = 1,
};

enum class MinimapCorner : int {
    TopRight    = 0,
    TopLeft     = 1,
    BottomRight = 2,
    BottomLeft  = 3,
};

struct PadCombo {
    WORD mask = 0;  // Bitmask of XINPUT_GAMEPAD_* buttons that must all be held
};

struct Config {
    // Hotkeys
    UINT bigMapKey      = 'N';     // Default: N (free under larp & Kerosene)
    UINT minimapKey     = 'O';     // Default: O (toggle corner minimap)
    std::string bigMapKeyName   = "N";
    std::string minimapKeyName  = "O";
    std::string bigMapPadName   = "LB+Down";
    std::string minimapPadName  = "LB+Up";
    std::string minimapCyclePad = "LB+Right";
    PadCombo bigMapPad;
    PadCombo minimapPad;
    PadCombo minimapCycle;

    // Display & Data
    UiLanguage uiLanguage    = detectSystemUiLanguage();
    MapSource source         = (detectSystemUiLanguage() == UiLanguage::En) ? MapSource::MapGenie : MapSource::Gamersky;
    MapTheme theme           = MapTheme::Night;
    bool onlineHdTiles       = true;
    bool minimapEnabled      = true;
    MinimapCorner minimapCorner = MinimapCorner::TopRight;
    float minimapSize        = 270.0f;   // DIP
    float minimapZoom        = 13.6f;    // Web Mercator zoom
    bool minimapRotate       = true;     // Heading-up vs North-up
    float minimapOpacity     = 0.90f;
    float bigMapOpacity      = 0.94f;
    bool hideCollected       = false;
    bool freezeOnBigMap      = true;     // Prevents character moving when panning with controller stick
    bool showRegions         = true;

    Calibration cal;

    void parseCombos();
    bool load(const std::filesystem::path& iniPath);
    bool save(const std::filesystem::path& iniPath) const;

    static UINT parseKeyName(const std::string& name, UINT fallback);
    static PadCombo parsePadCombo(const std::string& expr);
};

struct ProgressStore {
    std::unordered_set<std::string> collected;  // keys like "gs:12345" or "mg:1089807"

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
