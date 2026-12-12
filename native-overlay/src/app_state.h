#pragma once
#include <windows.h>
#include <d2d1_1.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include "config.h"
#include "map_data.h"
#include "native_map_cam.h"
#include "shared_state.h"

namespace lmap {

enum class MenuTab : int {
    Filters  = 0,  // 分类筛选
    Search   = 1,  // 搜索点位
    Settings = 2,  // 显示与校准
};

struct MenuListRow {
    enum class Kind { Group, Category, SearchResult, SettingItem };
    Kind kind = Kind::Group;
    MapSource source = MapSource::Gamersky;
    int groupIdx = -1;
    int catIdx = -1;
    int settingId = 0;
    MarkerRef markerRef{};
};

struct HitButton {
    int id = 0;
    D2D1_RECT_F rect{};
};

enum ButtonId : int {
    BTN_NONE = 0,
    BTN_CLOSE_MENU = 1,
    BTN_TAB_FILTERS = 2,
    BTN_TAB_SEARCH = 3,
    BTN_TAB_SETTINGS = 4,
    BTN_LANG_TOGGLE = 5,

    // Source & filter presets
    BTN_SRC_GAMERSKY = 10,
    BTN_SRC_MAPGENIE = 11,
    BTN_SRC_BOTH = 12,
    BTN_PRESET_CORE = 13,
    BTN_PRESET_ALL = 14,
    BTN_PRESET_NONE = 15,
    BTN_HIDE_COLLECTED = 16,

    // Search
    BTN_SEARCH_BOX = 20,
    BTN_SEARCH_CLEAR = 21,
    BTN_QUICK_TAG_0 = 22,
    BTN_QUICK_TAG_1 = 23,
    BTN_QUICK_TAG_2 = 24,
    BTN_QUICK_TAG_3 = 25,
    BTN_QUICK_TAG_4 = 26,

    // Detail card actions
    BTN_DETAIL_COLLECT = 30,
    BTN_DETAIL_TELEPORT = 31,
    BTN_DETAIL_UNPIN = 32,
    BTN_DETAIL_ALIGN_PLAYER = 33,

    // Settings items (clickable + keyboard adjustable)
    SET_OVERLAY_ENABLED = 40,
    SET_DETAIL_ON_HOVER = 41,
    SET_HIDE_COLLECTED = 42,
    SET_SHOW_BANNER = 43,
    SET_SHOW_NEARBY_HUD = 44,
    SET_ICON_SCALE = 45,
    SET_OVERLAY_OPACITY = 46,
    SET_SYNC_DELAY_MINUS = 47,
    SET_SYNC_DELAY_PLUS = 48,
    SET_OFFSET_X_MINUS = 49,
    SET_OFFSET_X_PLUS = 50,
    SET_OFFSET_Y_MINUS = 51,
    SET_OFFSET_Y_PLUS = 52,
    SET_OFFSET_RESET = 53,
    SET_UI_LANGUAGE = 54,
};

struct ProjectedPin {
    MarkerRef ref{};
    float sx = 0.0f;
    float sy = 0.0f;
    bool collected = false;
};

struct OverlayAppState {
    std::filesystem::path baseDir;
    std::filesystem::path iniPath;
    Config cfg;
    MapDataStore data;

    // Live GTA VI native world map camera snapshot (updated at display refresh rate)
    NativeMapSnapshot nativeMap;

    // Viewport geometry (DIPs)
    float viewW = 1920.0f;
    float viewH = 1080.0f;
    D2D1_RECT_F menuRect{};
    D2D1_RECT_F listRect{};
    D2D1_RECT_F detailRect{};
    std::vector<HitButton> buttons;

    // Projected pins cached each frame for instant hover picking
    std::vector<ProjectedPin> visiblePins;

    // Control Menu & Interaction State (pure Keyboard & Mouse)
    bool menuOpen = false;
    MenuTab activeTab = MenuTab::Filters;

    // Live cursor position in overlay DIPs (tracked even when click-through!)
    float mouseX = 0.0f;
    float mouseY = 0.0f;

    // Marker selection: hovered on native map OR pinned from search/menu
    MarkerRef hoveredMarker{};
    MarkerRef pinnedMarker{};
    float detailScroll = 0.0f;

    // Menu list scroll
    float listScroll = 0.0f;
    float listMaxScroll = 0.0f;
    int listCursor = 0;
    std::vector<MenuListRow> menuRows;

    // Search state
    std::wstring searchW;
    bool searchFocused = false;
    bool searchDirty = false;
    std::vector<MarkerRef> searchResults;

    // Transient toast feedback
    std::wstring toastText;
    double toastTimer = 0.0;
    double animTime = 0.0;

    MarkerRef activeDetailMarker() const {
        if (pinnedMarker.valid()) return pinnedMarker;
        if (cfg.showDetailOnHover && hoveredMarker.valid()) return hoveredMarker;
        return {};
    }

    void markerWorldPos(const Marker& m, double& wx, double& wy) const {
        wx = m.wx + cfg.offsetWx;
        wy = m.wy + cfg.offsetWy;
    }

    void showToast(const std::wstring& msg, double seconds = 2.4) {
        toastText = msg;
        toastTimer = seconds;
    }

    void saveConfig() const {
        cfg.save(iniPath);
    }

    void rebuildMenuRows(const PlayerTelemetry& tel) {
        menuRows.clear();
        if (activeTab == MenuTab::Filters) {
            auto appendDs = [&](const Dataset& ds) {
                if (!ds.loaded) return;
                for (int gi = 0; gi < static_cast<int>(ds.groups.size()); ++gi) {
                    MenuListRow gr;
                    gr.kind = MenuListRow::Kind::Group;
                    gr.source = ds.source;
                    gr.groupIdx = gi;
                    menuRows.push_back(gr);
                    if (ds.groups[gi].expanded) {
                        for (int ci : ds.groups[gi].categoryIndices) {
                            MenuListRow cr;
                            cr.kind = MenuListRow::Kind::Category;
                            cr.source = ds.source;
                            cr.groupIdx = gi;
                            cr.catIdx = ci;
                            menuRows.push_back(cr);
                        }
                    }
                }
            };
            if (cfg.source == MapSource::Gamersky || cfg.source == MapSource::Both) appendDs(data.gamersky);
            if (cfg.source == MapSource::MapGenie || cfg.source == MapSource::Both) appendDs(data.mapgenie);
        } else if (activeTab == MenuTab::Search) {
            if (searchDirty) {
                std::string q = MapDataStore::wideToUtf8(searchW);
                data.search(cfg.source, q, tel.wx, tel.wy, cfg.hideCollected, searchResults, 120);
                searchDirty = false;
            }
            for (const auto& ref : searchResults) {
                MenuListRow sr;
                sr.kind = MenuListRow::Kind::SearchResult;
                sr.source = ref.source;
                sr.markerRef = ref;
                menuRows.push_back(sr);
            }
        } else {
            // Settings rows
            const int ids[] = {
                SET_UI_LANGUAGE,
                SET_OVERLAY_ENABLED,
                SET_DETAIL_ON_HOVER,
                SET_HIDE_COLLECTED,
                SET_SHOW_BANNER,
                SET_SHOW_NEARBY_HUD,
                SET_SYNC_DELAY_PLUS,
                SET_ICON_SCALE,
                SET_OVERLAY_OPACITY,
                SET_OFFSET_X_PLUS,
                SET_OFFSET_Y_PLUS,
                SET_OFFSET_RESET,
            };
            for (int id : ids) {
                MenuListRow r;
                r.kind = MenuListRow::Kind::SettingItem;
                r.settingId = id;
                menuRows.push_back(r);
            }
        }

        if (menuRows.empty()) {
            listCursor = 0;
        } else {
            listCursor = std::clamp(listCursor, 0, static_cast<int>(menuRows.size()) - 1);
        }
    }
};

}  // namespace lmap
