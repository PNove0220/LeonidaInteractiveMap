#pragma once
#include <windows.h>
#include <d2d1_1.h>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include "config.h"
#include "map_data.h"
#include "shared_state.h"

namespace lmap {

enum class UiFocus : int {
    MapCanvas = 0,
    Sidebar   = 1,
};

struct SidebarRow {
    enum class Kind { Group, Category, SearchResult };
    Kind kind = Kind::Group;
    MapSource source = MapSource::Gamersky;
    int groupIdx = -1;
    int catIdx = -1;
    MarkerRef markerRef{};
};

struct HitButton {
    int id = 0;
    D2D1_RECT_F rect{};
};

enum ButtonId : int {
    BTN_NONE = 0,
    BTN_SRC_GAMERSKY = 1,
    BTN_SRC_MAPGENIE = 2,
    BTN_SRC_BOTH = 3,
    BTN_THEME_TOGGLE = 4,
    BTN_MINIMAP_TOGGLE = 5,
    BTN_MINIMAP_ROTATE = 6,
    BTN_RECENTER = 7,
    BTN_CLOSE = 8,
    BTN_SEARCH_BOX = 9,
    BTN_SEARCH_CLEAR = 10,
    BTN_PRESET_CORE = 11,
    BTN_PRESET_ALL = 12,
    BTN_PRESET_NONE = 13,
    BTN_HIDE_COLLECTED = 14,
    BTN_DETAIL_COLLECT = 15,
    BTN_DETAIL_TELEPORT = 16,
    BTN_DETAIL_CALIBRATE = 17,
    BTN_DETAIL_CAL_RESET = 18,
    BTN_DETAIL_CLOSE = 19,
    BTN_SIDEBAR_TOGGLE = 20,
    BTN_FREEZE_TOGGLE = 21,
    BTN_HD_TILES_TOGGLE = 22,
    BTN_LANG_TOGGLE = 23,
};

struct OverlayAppState {
    std::filesystem::path baseDir;
    std::filesystem::path iniPath;
    Config cfg;
    MapDataStore data;

    // Live camera state in normalized z=8 tile(127,127) space [0, 1]
    double camTx = 0.56;
    double camTy = 0.53;
    double zoom  = 11.4;      // Effective Web Mercator zoom (9.5 .. 16.0)
    double targetTx = 0.56;
    double targetTy = 0.53;
    double targetZoom = 11.4;
    bool smoothFly = false;
    bool camInitialized = false;

    // Viewport geometry (computed each frame in DIPs)
    float viewW = 1920.0f;
    float viewH = 1080.0f;
    D2D1_RECT_F modalRect{};
    D2D1_RECT_F topBarRect{};
    D2D1_RECT_F sidebarRect{};
    D2D1_RECT_F sidebarListRect{};
    D2D1_RECT_F mapRect{};
    D2D1_RECT_F detailRect{};
    D2D1_RECT_F bottomBarRect{};
    std::vector<HitButton> buttons;

    // Interactive state
    bool bigMapOpen = false;
    bool sidebarCollapsed = false;
    UiFocus focus = UiFocus::MapCanvas;
    bool usingGamepad = false;

    // Crosshair (used by gamepad on map canvas, centered in mapRect)
    float crossX = 0.0f;
    float crossY = 0.0f;

    // Mouse state
    float mouseX = 0.0f;
    float mouseY = 0.0f;
    bool dragging = false;
    float dragLastX = 0.0f;
    float dragLastY = 0.0f;
    float dragAccumDist = 0.0f;

    // Sidebar & Search
    std::wstring searchW;
    bool searchFocused = false;
    float sidebarScroll = 0.0f;
    float sidebarMaxScroll = 0.0f;
    int sidebarCursor = 0;
    std::vector<SidebarRow> sidebarRows;
    std::vector<MarkerRef> searchResults;
    bool searchDirty = false;

    // Marker selection / hover / detail scroll
    MarkerRef hoveredMarker{};
    MarkerRef selectedMarker{};
    float detailScroll = 0.0f;

    // Transient UI toast banner inside overlay
    std::wstring toastText;
    double toastTimer = 0.0;

    // Coordinate conversions between tile01 [0,1] and screen DIP on mapRect
    double pixelsPerTile01() const {
        return 256.0 * std::pow(2.0, zoom - 8.0);
    }

    void tile01ToScreen(double tx, double ty, float& sx, float& sy) const {
        double scale = pixelsPerTile01();
        float cx = (mapRect.left + mapRect.right) * 0.5f;
        float cy = (mapRect.top + mapRect.bottom) * 0.5f;
        sx = static_cast<float>(cx + (tx - camTx) * scale);
        sy = static_cast<float>(cy + (ty - camTy) * scale);
    }

    void screenToTile01(float sx, float sy, double& tx, double& ty) const {
        double scale = pixelsPerTile01();
        float cx = (mapRect.left + mapRect.right) * 0.5f;
        float cy = (mapRect.top + mapRect.bottom) * 0.5f;
        tx = camTx + (sx - cx) / scale;
        ty = camTy + (sy - cy) / scale;
    }

    void flyTo(double tx, double ty, double z = -1.0) {
        targetTx = std::clamp(tx, 0.05, 0.95);
        targetTy = std::clamp(ty, 0.05, 0.95);
        targetZoom = (z > 0.0) ? std::clamp(z, 9.2, 16.0) : std::max(zoom, 13.0);
        smoothFly = true;
    }

    void showToast(const std::wstring& msg, double seconds = 2.6) {
        toastText = msg;
        toastTimer = seconds;
    }

    void saveConfig() const {
        cfg.save(iniPath);
    }

    void rebuildSidebarRows(const PlayerTelemetry& tel) {
        sidebarRows.clear();
        if (!searchW.empty()) {
            if (searchDirty) {
                std::string q = MapDataStore::wideToUtf8(searchW);
                data.search(cfg.source, q, tel.wx, tel.wy, cfg.hideCollected, searchResults, 120);
                searchDirty = false;
            }
            for (const auto& ref : searchResults) {
                SidebarRow r;
                r.kind = SidebarRow::Kind::SearchResult;
                r.source = ref.source;
                r.markerRef = ref;
                sidebarRows.push_back(r);
            }
        } else {
            auto appendDataset = [&](const Dataset& ds) {
                if (!ds.loaded) return;
                for (int gi = 0; gi < static_cast<int>(ds.groups.size()); ++gi) {
                    SidebarRow gr;
                    gr.kind = SidebarRow::Kind::Group;
                    gr.source = ds.source;
                    gr.groupIdx = gi;
                    sidebarRows.push_back(gr);
                    if (ds.groups[gi].expanded) {
                        for (int ci : ds.groups[gi].categoryIndices) {
                            SidebarRow cr;
                            cr.kind = SidebarRow::Kind::Category;
                            cr.source = ds.source;
                            cr.groupIdx = gi;
                            cr.catIdx = ci;
                            sidebarRows.push_back(cr);
                        }
                    }
                }
            };
            if (cfg.source == MapSource::Gamersky || cfg.source == MapSource::Both) appendDataset(data.gamersky);
            if (cfg.source == MapSource::MapGenie || cfg.source == MapSource::Both) appendDataset(data.mapgenie);
        }

        if (sidebarRows.empty()) {
            sidebarCursor = 0;
        } else {
            sidebarCursor = std::clamp(sidebarCursor, 0, static_cast<int>(sidebarRows.size()) - 1);
        }
    }
};

}  // namespace lmap
