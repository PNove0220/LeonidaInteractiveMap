#include "config.h"
#include "json_mini.h"
#include <xinput.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace lmap {

namespace {
std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string toLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool parseBool(const std::string& v, bool def) {
    std::string l = toLower(trim(v));
    if (l == "1" || l == "true" || l == "yes" || l == "on") return true;
    if (l == "0" || l == "false" || l == "no" || l == "off") return false;
    return def;
}
}  // namespace

UINT Config::parseKeyName(const std::string& name, UINT fallback) {
    std::string u = trim(name);
    for (char& c : u) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (u.empty() || u == "NONE") return 0;
    if (u.size() == 1 && ((u[0] >= 'A' && u[0] <= 'Z') || (u[0] >= '0' && u[0] <= '9'))) {
        return static_cast<UINT>(u[0]);
    }
    if (u.size() >= 2 && u[0] == 'F') {
        int n = std::atoi(u.c_str() + 1);
        if (n >= 1 && n <= 12) return static_cast<UINT>(VK_F1 + n - 1);
    }
    if (u == "HOME") return VK_HOME;
    if (u == "END") return VK_END;
    if (u == "PGUP" || u == "PAGEUP") return VK_PRIOR;
    if (u == "PGDN" || u == "PAGEDOWN") return VK_NEXT;
    if (u == "TAB") return VK_TAB;
    if (u == "DELETE" || u == "DEL") return VK_DELETE;
    if (u == "OEM_3" || u == "GRAVE") return VK_OEM_3;
    if (u.rfind("0X", 0) == 0) {
        return static_cast<UINT>(std::strtoul(u.c_str() + 2, nullptr, 16));
    }
    return fallback;
}

PadCombo Config::parsePadCombo(const std::string& expr) {
    PadCombo pc{};
    std::string s = toLower(trim(expr));
    if (s.empty() || s == "none") return pc;

    size_t start = 0;
    while (start < s.size()) {
        size_t plus = s.find('+', start);
        std::string tok = trim(plus == std::string::npos ? s.substr(start) : s.substr(start, plus - start));
        if (tok == "lb" || tok == "l1") pc.mask |= XINPUT_GAMEPAD_LEFT_SHOULDER;
        else if (tok == "rb" || tok == "r1") pc.mask |= XINPUT_GAMEPAD_RIGHT_SHOULDER;
        else if (tok == "up" || tok == "dpad_up") pc.mask |= XINPUT_GAMEPAD_DPAD_UP;
        else if (tok == "down" || tok == "dpad_down") pc.mask |= XINPUT_GAMEPAD_DPAD_DOWN;
        else if (tok == "left" || tok == "dpad_left") pc.mask |= XINPUT_GAMEPAD_DPAD_LEFT;
        else if (tok == "right" || tok == "dpad_right") pc.mask |= XINPUT_GAMEPAD_DPAD_RIGHT;
        else if (tok == "a" || tok == "cross") pc.mask |= XINPUT_GAMEPAD_A;
        else if (tok == "b" || tok == "circle") pc.mask |= XINPUT_GAMEPAD_B;
        else if (tok == "x" || tok == "square") pc.mask |= XINPUT_GAMEPAD_X;
        else if (tok == "y" || tok == "triangle") pc.mask |= XINPUT_GAMEPAD_Y;
        else if (tok == "view" || tok == "back" || tok == "select" || tok == "share") pc.mask |= XINPUT_GAMEPAD_BACK;
        else if (tok == "menu" || tok == "start" || tok == "options") pc.mask |= XINPUT_GAMEPAD_START;
        else if (tok == "ls" || tok == "l3") pc.mask |= XINPUT_GAMEPAD_LEFT_THUMB;
        else if (tok == "rs" || tok == "r3") pc.mask |= XINPUT_GAMEPAD_RIGHT_THUMB;

        if (plus == std::string::npos) break;
        start = plus + 1;
    }
    return pc;
}

void Config::parseCombos() {
    bigMapKey = parseKeyName(bigMapKeyName, 'N');
    minimapKey = parseKeyName(minimapKeyName, 'O');
    bigMapPad = parsePadCombo(bigMapPadName);
    minimapPad = parsePadCombo(minimapPadName);
    minimapCycle = parsePadCombo(minimapCyclePad);
}

bool Config::load(const std::filesystem::path& iniPath) {
    parseCombos();
    std::ifstream f(iniPath);
    if (!f.is_open()) {
        save(iniPath);
        return false;
    }
    std::string line;
    while (std::getline(f, line)) {
        std::string t = trim(line);
        if (t.empty() || t[0] == '#' || t[0] == ';' || t[0] == '[') continue;
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string k = toLower(trim(t.substr(0, eq)));
        std::string v = trim(t.substr(eq + 1));

        if (k == "bigmap_key") bigMapKeyName = v;
        else if (k == "minimap_key") minimapKeyName = v;
        else if (k == "bigmap_pad") bigMapPadName = v;
        else if (k == "minimap_pad") minimapPadName = v;
        else if (k == "minimap_cycle_pad") minimapCyclePad = v;
        else if (k == "ui_language" || k == "language") {
            std::string l = toLower(v);
            if (l == "en" || l == "english") uiLanguage = UiLanguage::En;
            else if (l == "zh" || l == "cn" || l == "chinese") uiLanguage = UiLanguage::Zh;
        } else if (k == "source") {
            std::string l = toLower(v);
            if (l == "mapgenie" || l == "en") source = MapSource::MapGenie;
            else if (l == "both" || l == "all") source = MapSource::Both;
            else source = MapSource::Gamersky;
        } else if (k == "theme") {
            theme = (toLower(v) == "day") ? MapTheme::Day : MapTheme::Night;
        } else if (k == "online_hd_tiles") {
            onlineHdTiles = parseBool(v, true);
        } else if (k == "minimap_enabled") {
            minimapEnabled = parseBool(v, true);
        } else if (k == "minimap_corner") {
            std::string l = toLower(v);
            if (l == "top_left") minimapCorner = MinimapCorner::TopLeft;
            else if (l == "bottom_right") minimapCorner = MinimapCorner::BottomRight;
            else if (l == "bottom_left") minimapCorner = MinimapCorner::BottomLeft;
            else minimapCorner = MinimapCorner::TopRight;
        } else if (k == "minimap_size") {
            minimapSize = std::clamp(static_cast<float>(std::atof(v.c_str())), 160.0f, 480.0f);
        } else if (k == "minimap_zoom") {
            minimapZoom = std::clamp(static_cast<float>(std::atof(v.c_str())), 11.5f, 15.5f);
        } else if (k == "minimap_rotate") {
            minimapRotate = parseBool(v, true);
        } else if (k == "minimap_opacity") {
            minimapOpacity = std::clamp(static_cast<float>(std::atof(v.c_str())), 0.25f, 1.0f);
        } else if (k == "bigmap_opacity") {
            bigMapOpacity = std::clamp(static_cast<float>(std::atof(v.c_str())), 0.40f, 1.0f);
        } else if (k == "hide_collected") {
            hideCollected = parseBool(v, false);
        } else if (k == "freeze_on_bigmap") {
            freezeOnBigMap = parseBool(v, true);
        } else if (k == "show_regions") {
            showRegions = parseBool(v, true);
        } else if (k == "cal_ax") {
            double val = std::atof(v.c_str());
            if (std::fabs(val) > 1e-9) cal.ax = val;
        } else if (k == "cal_bx") {
            cal.bx = std::atof(v.c_str());
        } else if (k == "cal_ay") {
            double val = std::atof(v.c_str());
            if (std::fabs(val) > 1e-9) cal.ay = val;
        } else if (k == "cal_by") {
            cal.by = std::atof(v.c_str());
        }
    }
    parseCombos();
    return true;
}

bool Config::save(const std::filesystem::path& iniPath) const {
    std::error_code ec;
    std::filesystem::create_directories(iniPath.parent_path(), ec);
    std::ofstream f(iniPath);
    if (!f.is_open()) return false;

    const char* srcStr = source == MapSource::MapGenie ? "mapgenie"
                       : (source == MapSource::Both ? "both" : "gamersky");
    const char* themeStr = theme == MapTheme::Day ? "day" : "night";
    const char* cornerStr = minimapCorner == MinimapCorner::TopLeft ? "top_left"
                          : minimapCorner == MinimapCorner::BottomRight ? "bottom_right"
                          : minimapCorner == MinimapCorner::BottomLeft ? "bottom_left"
                          : "top_right";

    f << "# LeonidaMapOverlay configuration (GTA VI / larp / ViceHook)\n";
    f << "# Hotkeys: A-Z, 0-9, F1-F12, Home, End, PageUp, PageDown, Tab, or none\n";
    f << "# Pad combos: e.g. LB+Down, LB+Up, LB+Right, LB+View (Xbox/PS/SDL3 supported)\n\n";
    f << "[keys]\n";
    f << "bigmap_key=" << bigMapKeyName << "\n";
    f << "minimap_key=" << minimapKeyName << "\n";
    f << "bigmap_pad=" << bigMapPadName << "\n";
    f << "minimap_pad=" << minimapPadName << "\n";
    f << "minimap_cycle_pad=" << minimapCyclePad << "\n\n";

    f << "[display]\n";
    f << "ui_language=" << (uiLanguage == UiLanguage::En ? "en" : "zh") << "\n";
    f << "source=" << srcStr << "\n";
    f << "theme=" << themeStr << "\n";
    f << "online_hd_tiles=" << (onlineHdTiles ? 1 : 0) << "\n";
    f << "minimap_enabled=" << (minimapEnabled ? 1 : 0) << "\n";
    f << "minimap_corner=" << cornerStr << "\n";
    f << "minimap_size=" << static_cast<int>(minimapSize) << "\n";
    f << "minimap_zoom=" << minimapZoom << "\n";
    f << "minimap_rotate=" << (minimapRotate ? 1 : 0) << "\n";
    f << "minimap_opacity=" << minimapOpacity << "\n";
    f << "bigmap_opacity=" << bigMapOpacity << "\n";
    f << "hide_collected=" << (hideCollected ? 1 : 0) << "\n";
    f << "freeze_on_bigmap=" << (freezeOnBigMap ? 1 : 0) << "\n";
    f << "show_regions=" << (showRegions ? 1 : 0) << "\n\n";

    f << "[calibration]\n";
    char buf[128];
    std::snprintf(buf, sizeof(buf), "cal_ax=%.12e\ncal_bx=%.10f\ncal_ay=%.12e\ncal_by=%.10f\n",
                  cal.ax, cal.bx, cal.ay, cal.by);
    f << buf;
    return true;
}

bool ProgressStore::load(const std::filesystem::path& jsonPath) {
    std::ifstream f(jsonPath, std::ios::binary);
    if (!f.is_open()) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    Json root;
    if (!Json::parse(ss.str(), root)) return false;
    collected.clear();
    if (auto* arr = root.get("collected"); arr && arr->isArray()) {
        for (const auto& el : arr->arr) {
            if (el.isString()) collected.insert(el.str);
        }
    }
    return true;
}

bool ProgressStore::save(const std::filesystem::path& jsonPath) const {
    std::error_code ec;
    std::filesystem::create_directories(jsonPath.parent_path(), ec);
    std::ofstream f(jsonPath, std::ios::binary);
    if (!f.is_open()) return false;
    f << "{\"collected\":[";
    bool first = true;
    for (const auto& k : collected) {
        if (!first) f << ',';
        first = false;
        f << Json::escape(k);
    }
    f << "]}";
    return true;
}

}  // namespace lmap
