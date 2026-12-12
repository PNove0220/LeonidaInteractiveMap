#include "input_controller.h"
#include <xinput.h>
#include <algorithm>
#include <cmath>

namespace lmap {

namespace {
bool ptInRect(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

float applyDeadzone(SHORT raw, float dz = 0.18f) {
    float v = static_cast<float>(raw) / 32767.0f;
    float av = std::fabs(v);
    if (av < dz) return 0.0f;
    float s = (av - dz) / (1.0f - dz);
    return (v < 0.0f ? -1.0f : 1.0f) * s * s;  // quadratic curve for fine precision + fast pan
}

bool readEffectivePad(SharedBridge& bridge, vh::VhPad& out) {
    if (bridge.readPad(out)) return true;
    // Direct XInput fallback if ViceHook getPadState returned false or isn't exported
    for (DWORD i = 0; i < 4; ++i) {
        XINPUT_STATE xs{};
        if (XInputGetState(i, &xs) == ERROR_SUCCESS) {
            out.buttons = xs.Gamepad.wButtons;
            out.leftTrigger = xs.Gamepad.bLeftTrigger;
            out.rightTrigger = xs.Gamepad.bRightTrigger;
            out.thumbLX = xs.Gamepad.sThumbLX;
            out.thumbLY = xs.Gamepad.sThumbLY;
            out.thumbRX = xs.Gamepad.sThumbRX;
            out.thumbRY = xs.Gamepad.sThumbRY;
            return true;
        }
    }
    return false;
}

inline bool isEn(const OverlayAppState& st) {
    return st.cfg.uiLanguage == UiLanguage::En;
}

inline const wchar_t* tr(const OverlayAppState& st, const wchar_t* en, const wchar_t* zh) {
    return isEn(st) ? en : zh;
}

constexpr float kSidebarRowH = 30.0f;
}  // namespace

MarkerRef InputController::pickMarkerNearScreen(const OverlayAppState& st, float sx, float sy, float radiusDip) const {
    if (!ptInRect(st.mapRect, sx, sy)) return {};

    double tx0 = 0, ty0 = 0, tx1 = 0, ty1 = 0;
    st.screenToTile01(sx - radiusDip, sy - radiusDip, tx0, ty0);
    st.screenToTile01(sx + radiusDip, sy + radiusDip, tx1, ty1);

    MarkerRef best{};
    float bestDistSq = radiusDip * radiusDip;
    std::vector<int> candidates;

    auto scanDs = [&](const Dataset& ds) {
        if (!ds.loaded) return;
        ds.queryRect(tx0, ty0, tx1, ty1, candidates);
        for (int idx : candidates) {
            const auto& m = ds.markers[idx];
            if (m.catIndex >= 0 && !ds.categories[m.catIndex].enabled) continue;
            if (st.cfg.hideCollected && st.data.progress.isCollected(m.progressKey)) continue;
            float mx = 0, my = 0;
            st.tile01ToScreen(m.tx, m.ty, mx, my);
            float dx = mx - sx;
            float dy = my - sy;
            float d2 = dx * dx + dy * dy;
            if (d2 < bestDistSq) {
                bestDistSq = d2;
                best = {ds.source, idx};
            }
        }
    };

    if (st.cfg.source == MapSource::Gamersky || st.cfg.source == MapSource::Both) scanDs(st.data.gamersky);
    if (st.cfg.source == MapSource::MapGenie || st.cfg.source == MapSource::Both) scanDs(st.data.mapgenie);
    return best;
}

void InputController::snapDirectionalMarker(OverlayAppState& st, float dirX, float dirY) {
    float cx = (st.mapRect.left + st.mapRect.right) * 0.5f;
    float cy = (st.mapRect.top + st.mapRect.bottom) * 0.5f;

    double tx0 = 0, ty0 = 0, tx1 = 0, ty1 = 0;
    st.screenToTile01(st.mapRect.left, st.mapRect.top, tx0, ty0);
    st.screenToTile01(st.mapRect.right, st.mapRect.bottom, tx1, ty1);

    MarkerRef best{};
    double bestScore = 1e18;
    std::vector<int> candidates;

    auto scanDs = [&](const Dataset& ds) {
        if (!ds.loaded) return;
        ds.queryRect(tx0, ty0, tx1, ty1, candidates);
        for (int idx : candidates) {
            const auto& m = ds.markers[idx];
            if (m.catIndex >= 0 && !ds.categories[m.catIndex].enabled) continue;
            if (st.cfg.hideCollected && st.data.progress.isCollected(m.progressKey)) continue;
            MarkerRef ref{ds.source, idx};
            if (ref == st.selectedMarker) continue;
            float mx = 0, my = 0;
            st.tile01ToScreen(m.tx, m.ty, mx, my);
            float dx = mx - cx;
            float dy = my - cy;
            float dist = std::hypot(dx, dy);
            if (dist < 4.0f) continue;
            float dot = (dx * dirX + dy * dirY) / dist;
            if (dot < 0.45f) continue;
            // Prefer closer markers well aligned with the pressed direction
            double score = dist / (dot * dot);
            if (score < bestScore) {
                bestScore = score;
                best = ref;
            }
        }
    };

    if (st.cfg.source == MapSource::Gamersky || st.cfg.source == MapSource::Both) scanDs(st.data.gamersky);
    if (st.cfg.source == MapSource::MapGenie || st.cfg.source == MapSource::Both) scanDs(st.data.mapgenie);

    if (best.valid()) {
        if (const Marker* m = st.data.getMarker(best)) {
            st.selectedMarker = best;
            st.hoveredMarker = best;
            st.detailScroll = 0.0f;
            st.flyTo(m->tx, m->ty, st.zoom);
        }
    }
}

void InputController::ensureSidebarCursorVisible(OverlayAppState& st) {
    float listH = std::max(40.0f, st.sidebarListRect.bottom - st.sidebarListRect.top);
    float itemTop = st.sidebarCursor * kSidebarRowH;
    float itemBot = itemTop + kSidebarRowH;
    if (itemTop < st.sidebarScroll) {
        st.sidebarScroll = itemTop;
    } else if (itemBot > st.sidebarScroll + listH) {
        st.sidebarScroll = itemBot - listH;
    }
    st.sidebarScroll = std::clamp(st.sidebarScroll, 0.0f, std::max(0.0f, st.sidebarMaxScroll));
}

void InputController::activateSidebarRow(OverlayAppState& st, int rowIdx, bool toggleCheckbox) {
    if (rowIdx < 0 || rowIdx >= static_cast<int>(st.sidebarRows.size())) return;
    const auto row = st.sidebarRows[rowIdx];
    auto& ds = st.data.datasetFor(row.source);
    if (row.kind == SidebarRow::Kind::Group) {
        if (toggleCheckbox) {
            ds.toggleGroup(row.groupIdx);
        } else {
            ds.groups[row.groupIdx].expanded = !ds.groups[row.groupIdx].expanded;
        }
    } else if (row.kind == SidebarRow::Kind::Category) {
        if (row.catIdx >= 0 && row.catIdx < static_cast<int>(ds.categories.size())) {
            ds.categories[row.catIdx].enabled = !ds.categories[row.catIdx].enabled;
        }
    } else if (row.kind == SidebarRow::Kind::SearchResult) {
        if (const Marker* m = st.data.getMarker(row.markerRef)) {
            // Ensure marker's category is enabled so it shows on map
            if (m->catIndex >= 0 && m->catIndex < static_cast<int>(ds.categories.size())) {
                ds.categories[m->catIndex].enabled = true;
            }
            st.selectedMarker = row.markerRef;
            st.detailScroll = 0.0f;
            st.flyTo(m->tx, m->ty, std::max(st.zoom, 13.8));
            st.focus = UiFocus::MapCanvas;
        }
    }
}

void InputController::teleportToMarkerOrCrosshair(OverlayAppState& st, SharedBridge& bridge) {
    double wx = 0.0, wy = 0.0;
    std::string label = isEn(st) ? "Map Target" : "地图目标点";
    if (const Marker* m = st.data.getMarker(st.selectedMarker)) {
        st.cfg.cal.tile01ToWorld(m->tx, m->ty, wx, wy);
        label = m->title;
    } else {
        st.cfg.cal.tile01ToWorld(st.camTx, st.camTy, wx, wy);
    }
    bridge.requestTeleport(wx, wy, label);
    st.showToast(std::wstring(tr(st, L"Teleporting to: ", L"正在传送到: ")) + MapDataStore::utf8ToWide(label), 2.5);
    if (m_onToggleBigMap) m_onToggleBigMap(false);
}

void InputController::executeButton(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, int btnId) {
    switch (btnId) {
        case BTN_LANG_TOGGLE:
            st.cfg.uiLanguage = (st.cfg.uiLanguage == UiLanguage::En) ? UiLanguage::Zh : UiLanguage::En;
            st.saveConfig();
            st.showToast(isEn(st) ? L"UI Language: English" : L"界面语言: 简体中文");
            break;
        case BTN_SRC_GAMERSKY:
            st.cfg.source = MapSource::Gamersky;
            st.searchDirty = true;
            st.sidebarScroll = 0.0f;
            st.saveConfig();
            st.showToast(tr(st, L"Data Source: Gamersky (ZH)", L"已切换数据源: 游民星空 (中文)"));
            break;
        case BTN_SRC_MAPGENIE:
            st.cfg.source = MapSource::MapGenie;
            st.searchDirty = true;
            st.sidebarScroll = 0.0f;
            st.saveConfig();
            st.showToast(tr(st, L"Data Source: MapGenie (EN)", L"已切换数据源: MapGenie (英文)"));
            break;
        case BTN_SRC_BOTH:
            st.cfg.source = MapSource::Both;
            st.searchDirty = true;
            st.sidebarScroll = 0.0f;
            st.saveConfig();
            st.showToast(tr(st, L"Data Source: Gamersky + MapGenie (Merged)", L"已切换数据源: 游民星空 + MapGenie 双源合并"));
            break;
        case BTN_THEME_TOGGLE:
            st.cfg.theme = (st.cfg.theme == MapTheme::Night) ? MapTheme::Day : MapTheme::Night;
            st.saveConfig();
            st.showToast(st.cfg.theme == MapTheme::Day
                ? tr(st, L"Map Style: Day", L"地图风格: 日间模式")
                : tr(st, L"Map Style: Night", L"地图风格: 夜间模式"));
            break;
        case BTN_MINIMAP_TOGGLE:
            st.cfg.minimapEnabled = !st.cfg.minimapEnabled;
            bridge.minimapVisible.store(st.cfg.minimapEnabled, std::memory_order_relaxed);
            st.saveConfig();
            st.showToast(st.cfg.minimapEnabled
                ? tr(st, L"Corner Minimap: ON", L"角落小地图: 已开启")
                : tr(st, L"Corner Minimap: OFF", L"角落小地图: 已关闭"));
            break;
        case BTN_MINIMAP_ROTATE:
            st.cfg.minimapRotate = !st.cfg.minimapRotate;
            st.saveConfig();
            st.showToast(st.cfg.minimapRotate
                ? tr(st, L"Minimap Mode: Heading-Up", L"小地图模式: 跟随视角旋转")
                : tr(st, L"Minimap Mode: North-Up", L"小地图模式: 固定北朝上"));
            break;
        case BTN_RECENTER:
            if (tel.valid) {
                double ptx = 0.56, pty = 0.53;
                st.cfg.cal.worldToTile01(tel.wx, tel.wy, ptx, pty);
                st.flyTo(ptx, pty, std::max(st.zoom, 13.4));
                st.showToast(tr(st, L"Centered on player", L"已定位到当前玩家位置"));
            }
            break;
        case BTN_CLOSE:
            if (m_onToggleBigMap) m_onToggleBigMap(false);
            break;
        case BTN_SEARCH_BOX:
            st.searchFocused = true;
            st.focus = UiFocus::Sidebar;
            break;
        case BTN_SEARCH_CLEAR:
            st.searchW.clear();
            st.searchResults.clear();
            st.searchDirty = false;
            st.sidebarScroll = 0.0f;
            break;
        case BTN_PRESET_CORE:
            st.data.gamersky.applyPresetCoreCollectibles();
            st.data.mapgenie.applyPresetCoreCollectibles();
            st.showToast(tr(st, L"Preset: Core Collectibles & POIs", L"筛选预设: 核心收集与重要点位"));
            break;
        case BTN_PRESET_ALL:
            st.data.gamersky.setAllCategories(true);
            st.data.mapgenie.setAllCategories(true);
            st.showToast(tr(st, L"All marker categories enabled", L"已显示全部分类点位"));
            break;
        case BTN_PRESET_NONE:
            st.data.gamersky.setAllCategories(false);
            st.data.mapgenie.setAllCategories(false);
            st.showToast(tr(st, L"All markers hidden", L"已清空全部点位显示"));
            break;
        case BTN_HIDE_COLLECTED:
            st.cfg.hideCollected = !st.cfg.hideCollected;
            st.searchDirty = true;
            st.saveConfig();
            st.showToast(st.cfg.hideCollected
                ? tr(st, L"Hiding collected markers", L"已隐藏已收集点位")
                : tr(st, L"Showing collected markers", L"显示包含已收集点位"));
            break;
        case BTN_SIDEBAR_TOGGLE:
            st.sidebarCollapsed = !st.sidebarCollapsed;
            break;
        case BTN_FREEZE_TOGGLE:
            st.cfg.freezeOnBigMap = !st.cfg.freezeOnBigMap;
            bridge.freezeOnBigMap.store(st.cfg.freezeOnBigMap, std::memory_order_relaxed);
            st.saveConfig();
            st.showToast(st.cfg.freezeOnBigMap
                ? tr(st, L"Freeze player on map: ON", L"打开大地图时冻结角色: 开启")
                : tr(st, L"Freeze player on map: OFF", L"打开大地图时冻结角色: 关闭"));
            break;
        case BTN_HD_TILES_TOGGLE:
            st.cfg.onlineHdTiles = !st.cfg.onlineHdTiles;
            st.saveConfig();
            st.showToast(st.cfg.onlineHdTiles
                ? tr(st, L"Online HD Tile Cache: ON", L"高清在线瓦片缓存: 开启")
                : tr(st, L"Online HD Tile Cache: Offline Base Only", L"高清在线瓦片缓存: 仅离线底图"));
            break;
        case BTN_DETAIL_COLLECT:
            if (st.selectedMarker.valid()) {
                bool c = st.data.toggleCollected(st.selectedMarker);
                st.showToast(c
                    ? tr(st, L"✓ Marked as collected (saved)", L"✓ 已标记为已收集（已保存）")
                    : tr(st, L"Removed collected mark", L"已取消收集标记"));
            }
            break;
        case BTN_DETAIL_TELEPORT:
            teleportToMarkerOrCrosshair(st, bridge);
            break;
        case BTN_DETAIL_CALIBRATE:
            if (tel.valid && st.selectedMarker.valid()) {
                if (const Marker* m = st.data.getMarker(st.selectedMarker)) {
                    st.cfg.cal.calibrateAnchor(tel.wx, tel.wy, m->tx, m->ty);
                    st.saveConfig();
                    st.showToast(tr(st, L"⊕ Calibrated player coords to this marker & saved",
                                        L"⊕ 已将当前坐标校准对齐到此点位并保存"), 3.0);
                }
            } else {
                st.showToast(tr(st, L"Enter gameplay and select a landmark first",
                                    L"请先进入游戏并选中一个地标点位"));
            }
            break;
        case BTN_DETAIL_CAL_RESET:
            st.cfg.cal.resetDefault();
            st.saveConfig();
            st.showToast(tr(st, L"Restored default 99-point calibration", L"已恢复默认99点位高精度校准参数"));
            break;
        case BTN_DETAIL_CLOSE:
            st.selectedMarker = {};
            break;
        default:
            break;
    }
}

void InputController::updateFrame(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, double dt) {
    if (st.toastTimer > 0.0) {
        st.toastTimer = std::max(0.0, st.toastTimer - dt);
    }

    // Check bridge toggle requests dispatched from ViceHook keyboard handler
    if (bridge.toggleBigMapRequested.exchange(false)) {
        if (m_onToggleBigMap) m_onToggleBigMap(!st.bigMapOpen);
    }
    if (bridge.toggleMinimapRequested.exchange(false)) {
        st.cfg.minimapEnabled = !st.cfg.minimapEnabled;
        bridge.minimapVisible.store(st.cfg.minimapEnabled, std::memory_order_relaxed);
        st.saveConfig();
        vh::notify(isEn(st)
            ? (st.cfg.minimapEnabled ? "LeonidaMap: Minimap ON" : "LeonidaMap: Minimap OFF")
            : (st.cfg.minimapEnabled ? "LeonidaMap: 小地图已开启" : "LeonidaMap: 小地图已关闭"));
    }

    // Fallback global hotkey check when game process is in foreground (in case ViceHook keyboard handler missed a key)
    DWORD fgPid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &fgPid);
    bool ourProcessFg = (fgPid == GetCurrentProcessId());
    if (ourProcessFg && !st.searchFocused) {
        bool bigNow = (st.cfg.bigMapKey != 0) && ((GetAsyncKeyState(static_cast<int>(st.cfg.bigMapKey)) & 0x8000) != 0);
        if (bigNow && !m_prevBigKey && !st.bigMapOpen) {
            if (m_onToggleBigMap) m_onToggleBigMap(true);
        }
        m_prevBigKey = bigNow;

        bool miniNow = (st.cfg.minimapKey != 0) && ((GetAsyncKeyState(static_cast<int>(st.cfg.minimapKey)) & 0x8000) != 0);
        if (miniNow && !m_prevMiniKey && !st.bigMapOpen) {
            st.cfg.minimapEnabled = !st.cfg.minimapEnabled;
            bridge.minimapVisible.store(st.cfg.minimapEnabled, std::memory_order_relaxed);
            st.saveConfig();
            vh::notify(isEn(st)
                ? (st.cfg.minimapEnabled ? "LeonidaMap: Minimap ON" : "LeonidaMap: Minimap OFF")
                : (st.cfg.minimapEnabled ? "LeonidaMap: 小地图已开启" : "LeonidaMap: 小地图已关闭"));
        }
        m_prevMiniKey = miniNow;
    } else {
        m_prevBigKey = false;
        m_prevMiniKey = false;
    }

    // Smooth camera fly interpolation
    if (st.smoothFly) {
        double alpha = 1.0 - std::exp(-11.0 * dt);
        st.camTx += (st.targetTx - st.camTx) * alpha;
        st.camTy += (st.targetTy - st.camTy) * alpha;
        st.zoom  += (st.targetZoom - st.zoom) * alpha;
        if (std::fabs(st.targetTx - st.camTx) < 1e-6 &&
            std::fabs(st.targetTy - st.camTy) < 1e-6 &&
            std::fabs(st.targetZoom - st.zoom) < 0.005) {
            st.camTx = st.targetTx;
            st.camTy = st.targetTy;
            st.zoom = st.targetZoom;
            st.smoothFly = false;
        }
    }

    // --- Gamepad polling (ViceHook merged XInput+SDL3/DualSense + XInput fallback) ---
    vh::VhPad pad{};
    bool hasPad = ourProcessFg && readEffectivePad(bridge, pad);
    if (!hasPad) {
        m_prevButtons = 0;
        m_prevBigCombo = false;
        m_prevMiniCombo = false;
        m_prevCycleCombo = false;
        return;
    }

    WORD b = pad.buttons;
    WORD pressed = static_cast<WORD>(b & ~m_prevButtons);

    // Detect active gamepad usage to auto-switch prompt visuals
    bool anyPadActivity = (pressed != 0) ||
                          std::abs(pad.thumbLX) > 7500 || std::abs(pad.thumbLY) > 7500 ||
                          std::abs(pad.thumbRX) > 7500 || std::abs(pad.thumbRY) > 7500 ||
                          pad.leftTrigger > 35 || pad.rightTrigger > 35;
    if (anyPadActivity) st.usingGamepad = true;

    // 1. Global Gamepad Combos (work both in gameplay and inside Big Map)
    bool bigComboNow = (st.cfg.bigMapPad.mask != 0) && ((b & st.cfg.bigMapPad.mask) == st.cfg.bigMapPad.mask);
    if (bigComboNow && !m_prevBigCombo) {
        if (m_onToggleBigMap) m_onToggleBigMap(!st.bigMapOpen);
        m_prevBigCombo = true;
        m_prevButtons = b;
        return;
    }
    m_prevBigCombo = bigComboNow;

    bool miniComboNow = (st.cfg.minimapPad.mask != 0) && ((b & st.cfg.minimapPad.mask) == st.cfg.minimapPad.mask);
    if (miniComboNow && !m_prevMiniCombo) {
        st.cfg.minimapEnabled = !st.cfg.minimapEnabled;
        bridge.minimapVisible.store(st.cfg.minimapEnabled, std::memory_order_relaxed);
        st.saveConfig();
        if (st.bigMapOpen) {
            st.showToast(st.cfg.minimapEnabled
                ? tr(st, L"Corner Minimap: ON", L"角落小地图: 已开启")
                : tr(st, L"Corner Minimap: OFF", L"角落小地图: 已关闭"));
        } else {
            vh::notify(isEn(st)
                ? (st.cfg.minimapEnabled ? "LeonidaMap: Minimap ON" : "LeonidaMap: Minimap OFF")
                : (st.cfg.minimapEnabled ? "LeonidaMap: 小地图已开启" : "LeonidaMap: 小地图已关闭"));
        }
    }
    m_prevMiniCombo = miniComboNow;

    bool cycleComboNow = !st.bigMapOpen && (st.cfg.minimapCycle.mask != 0) &&
                         ((b & st.cfg.minimapCycle.mask) == st.cfg.minimapCycle.mask);
    if (cycleComboNow && !m_prevCycleCombo) {
        // Cycle minimap zoom: 12.8 -> 13.6 -> 14.4 -> 12.8 & toggle rotation on wrap
        if (st.cfg.minimapZoom < 13.2f) st.cfg.minimapZoom = 13.6f;
        else if (st.cfg.minimapZoom < 14.0f) st.cfg.minimapZoom = 14.4f;
        else {
            st.cfg.minimapZoom = 12.8f;
            st.cfg.minimapRotate = !st.cfg.minimapRotate;
        }
        st.saveConfig();
        vh::notify(isEn(st)
            ? (st.cfg.minimapRotate ? "LeonidaMap: Minimap zoom/rotate cycled" : "LeonidaMap: Minimap North-Up")
            : (st.cfg.minimapRotate ? "LeonidaMap: 小地图缩放/旋转已切换" : "LeonidaMap: 小地图已切换为北朝上"));
    }
    m_prevCycleCombo = cycleComboNow;

    // 2. Big Map interactive gamepad controls
    if (st.bigMapOpen) {
        float lx = applyDeadzone(pad.thumbLX);
        float ly = applyDeadzone(pad.thumbLY);
        float rx = applyDeadzone(pad.thumbRX);
        float ry = applyDeadzone(pad.thumbRY);
        float lt = (pad.leftTrigger > 18) ? static_cast<float>(pad.leftTrigger - 18) / 237.0f : 0.0f;
        float rt = (pad.rightTrigger > 18) ? static_cast<float>(pad.rightTrigger - 18) / 237.0f : 0.0f;

        // LB toggles focus between Map Canvas and Left Sidebar (unless LB is held with D-pad combo)
        if ((pressed & XINPUT_GAMEPAD_LEFT_SHOULDER) && !(b & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN))) {
            if (st.sidebarCollapsed) st.sidebarCollapsed = false;
            st.focus = (st.focus == UiFocus::MapCanvas) ? UiFocus::Sidebar : UiFocus::MapCanvas;
            st.searchFocused = false;
        }

        // RB cycles Data Source: Gamersky -> MapGenie -> Both
        if (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) {
            int next = (static_cast<int>(st.cfg.source) + 1) % 3;
            executeButton(st, bridge, tel, BTN_SRC_GAMERSKY + next);
        }

        // R3 (Right Stick Click) toggles Day / Night theme
        if (pressed & XINPUT_GAMEPAD_RIGHT_THUMB) {
            executeButton(st, bridge, tel, BTN_THEME_TOGGLE);
        }

        // L3 (Left Stick Click) toggles Hide Collected
        if (pressed & XINPUT_GAMEPAD_LEFT_THUMB) {
            executeButton(st, bridge, tel, BTN_HIDE_COLLECTED);
        }

        // Y (Triangle) recenters on Player
        if (pressed & XINPUT_GAMEPAD_Y) {
            executeButton(st, bridge, tel, BTN_RECENTER);
        }

        // X (Square) teleports to selected marker or crosshair
        if (pressed & XINPUT_GAMEPAD_X) {
            teleportToMarkerOrCrosshair(st, bridge);
        }

        // B (Circle) backs out cleanly
        if (pressed & XINPUT_GAMEPAD_B) {
            if (st.focus == UiFocus::Sidebar) {
                st.focus = UiFocus::MapCanvas;
            } else if (st.selectedMarker.valid()) {
                st.selectedMarker = {};
            } else if (m_onToggleBigMap) {
                m_onToggleBigMap(false);
            }
        }

        // RT / LT smooth zoom
        if (rt > 0.0f || lt > 0.0f) {
            st.smoothFly = false;
            st.zoom = std::clamp(st.zoom + (rt - lt) * 3.4 * dt, 9.2, 16.0);
        }

        // D-pad repeat helper
        WORD dpadMask = static_cast<WORD>(b & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN |
                                               XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT));
        WORD dpadTrigger = static_cast<WORD>(pressed & dpadMask);
        if (dpadMask != 0 && !(b & XINPUT_GAMEPAD_LEFT_SHOULDER)) {
            if (dpadMask != m_dpadHeldBit) {
                m_dpadHeldBit = dpadMask;
                m_dpadRepeatTimer = 0.34;
            } else {
                m_dpadRepeatTimer -= dt;
                if (m_dpadRepeatTimer <= 0.0) {
                    dpadTrigger = dpadMask;
                    m_dpadRepeatTimer = 0.085;
                }
            }
        } else {
            m_dpadHeldBit = 0;
            m_dpadRepeatTimer = 0.0;
        }

        if (st.focus == UiFocus::MapCanvas) {
            // Left Stick smoothly pans the map (speed scales inversely with zoom)
            if (std::fabs(lx) > 0.0f || std::fabs(ly) > 0.0f) {
                st.smoothFly = false;
                double panPxPerSec = 900.0;
                double scale = st.pixelsPerTile01();
                st.camTx = std::clamp(st.camTx + (lx * panPxPerSec * dt) / scale, 0.02, 0.98);
                st.camTy = std::clamp(st.camTy - (ly * panPxPerSec * dt) / scale, 0.02, 0.98);
            }
            // Right Stick scrolls detail card if open, otherwise fine-pans map
            if (st.selectedMarker.valid() && std::fabs(ry) > 0.0f) {
                st.detailScroll = std::max(0.0f, st.detailScroll - ry * 380.0f * static_cast<float>(dt));
            } else if (std::fabs(rx) > 0.0f || std::fabs(ry) > 0.0f) {
                st.smoothFly = false;
                double finePxPerSec = 320.0;
                double scale = st.pixelsPerTile01();
                st.camTx = std::clamp(st.camTx + (rx * finePxPerSec * dt) / scale, 0.02, 0.98);
                st.camTy = std::clamp(st.camTy - (ry * finePxPerSec * dt) / scale, 0.02, 0.98);
            }

            // Crosshair auto-hover marker under map center
            st.crossX = (st.mapRect.left + st.mapRect.right) * 0.5f;
            st.crossY = (st.mapRect.top + st.mapRect.bottom) * 0.5f;
            if (st.usingGamepad) {
                st.hoveredMarker = pickMarkerNearScreen(st, st.crossX, st.crossY, 26.0f);
            }

            // D-Pad magnetically snaps to nearest visible marker in that direction
            if (dpadTrigger && !(b & XINPUT_GAMEPAD_LEFT_SHOULDER)) {
                if (dpadTrigger & XINPUT_GAMEPAD_DPAD_UP) snapDirectionalMarker(st, 0.0f, -1.0f);
                else if (dpadTrigger & XINPUT_GAMEPAD_DPAD_DOWN) snapDirectionalMarker(st, 0.0f, 1.0f);
                else if (dpadTrigger & XINPUT_GAMEPAD_DPAD_LEFT) snapDirectionalMarker(st, -1.0f, 0.0f);
                else if (dpadTrigger & XINPUT_GAMEPAD_DPAD_RIGHT) snapDirectionalMarker(st, 1.0f, 0.0f);
            }

            // A (Cross): select marker under crosshair, or toggle collected if already selected
            if (pressed & XINPUT_GAMEPAD_A) {
                if (st.hoveredMarker.valid()) {
                    if (st.selectedMarker == st.hoveredMarker) {
                        executeButton(st, bridge, tel, BTN_DETAIL_COLLECT);
                    } else {
                        st.selectedMarker = st.hoveredMarker;
                        st.detailScroll = 0.0f;
                    }
                } else if (st.selectedMarker.valid()) {
                    executeButton(st, bridge, tel, BTN_DETAIL_COLLECT);
                }
            }
        } else {
            // Sidebar focus mode
            st.rebuildSidebarRows(tel);
            if (std::fabs(ly) > 0.0f) {
                st.sidebarScroll = std::clamp(st.sidebarScroll - ly * 480.0f * static_cast<float>(dt),
                                              0.0f, std::max(0.0f, st.sidebarMaxScroll));
            }
            if (dpadTrigger && !st.sidebarRows.empty() && !(b & XINPUT_GAMEPAD_LEFT_SHOULDER)) {
                if (dpadTrigger & XINPUT_GAMEPAD_DPAD_UP) {
                    st.sidebarCursor = (st.sidebarCursor - 1 + static_cast<int>(st.sidebarRows.size())) %
                                       static_cast<int>(st.sidebarRows.size());
                    ensureSidebarCursorVisible(st);
                } else if (dpadTrigger & XINPUT_GAMEPAD_DPAD_DOWN) {
                    st.sidebarCursor = (st.sidebarCursor + 1) % static_cast<int>(st.sidebarRows.size());
                    ensureSidebarCursorVisible(st);
                } else if (dpadTrigger & XINPUT_GAMEPAD_DPAD_RIGHT) {
                    const auto& r = st.sidebarRows[st.sidebarCursor];
                    if (r.kind == SidebarRow::Kind::Group) {
                        st.data.datasetFor(r.source).groups[r.groupIdx].expanded = true;
                    }
                } else if (dpadTrigger & XINPUT_GAMEPAD_DPAD_LEFT) {
                    const auto& r = st.sidebarRows[st.sidebarCursor];
                    auto& ds = st.data.datasetFor(r.source);
                    if (r.kind == SidebarRow::Kind::Group) {
                        ds.groups[r.groupIdx].expanded = false;
                    } else if (r.kind == SidebarRow::Kind::Category) {
                        ds.groups[r.groupIdx].expanded = false;
                    }
                }
            }
            if (pressed & XINPUT_GAMEPAD_A) {
                activateSidebarRow(st, st.sidebarCursor, true);
            }
        }
    }

    m_prevButtons = b;
}

void InputController::onMouseMove(OverlayAppState& st, float x, float y) {
    if (std::hypot(x - st.mouseX, y - st.mouseY) > 2.5f) {
        st.usingGamepad = false;
    }
    st.mouseX = x;
    st.mouseY = y;

    if (st.dragging) {
        float dx = x - st.dragLastX;
        float dy = y - st.dragLastY;
        st.dragLastX = x;
        st.dragLastY = y;
        st.dragAccumDist += std::hypot(dx, dy);
        st.smoothFly = false;
        double scale = st.pixelsPerTile01();
        st.camTx = std::clamp(st.camTx - dx / scale, 0.02, 0.98);
        st.camTy = std::clamp(st.camTy - dy / scale, 0.02, 0.98);
        return;
    }

    if (ptInRect(st.mapRect, x, y) && !(st.selectedMarker.valid() && ptInRect(st.detailRect, x, y))) {
        st.hoveredMarker = pickMarkerNearScreen(st, x, y, 18.0f);
    } else {
        st.hoveredMarker = {};
    }
}

void InputController::onLButtonDown(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, float x, float y) {
    st.usingGamepad = false;
    st.mouseX = x;
    st.mouseY = y;
    st.searchFocused = false;

    // 1. Check all clickable toolbar/sidebar/detail buttons first
    for (const auto& btn : st.buttons) {
        if (ptInRect(btn.rect, x, y)) {
            executeButton(st, bridge, tel, btn.id);
            return;
        }
    }

    // 2. Detail card consumes clicks inside it
    if (st.selectedMarker.valid() && ptInRect(st.detailRect, x, y)) {
        return;
    }

    // 3. Sidebar list item click
    if (!st.sidebarCollapsed && ptInRect(st.sidebarListRect, x, y)) {
        st.focus = UiFocus::Sidebar;
        float relY = (y - st.sidebarListRect.top) + st.sidebarScroll;
        int rowIdx = static_cast<int>(relY / kSidebarRowH);
        if (rowIdx >= 0 && rowIdx < static_cast<int>(st.sidebarRows.size())) {
            st.sidebarCursor = rowIdx;
            const auto& row = st.sidebarRows[rowIdx];
            // Clicking the right checkbox area on a Group toggles all its categories; clicking name expands/collapses
            bool clickedCheckbox = (row.kind == SidebarRow::Kind::Group && x >= st.sidebarListRect.right - 64.0f);
            activateSidebarRow(st, rowIdx, clickedCheckbox);
        }
        return;
    }

    // 4. Map canvas: begin drag (actual click handled on LButtonUp if drag distance < 6 dip)
    if (ptInRect(st.mapRect, x, y)) {
        st.focus = UiFocus::MapCanvas;
        st.dragging = true;
        st.dragLastX = x;
        st.dragLastY = y;
        st.dragAccumDist = 0.0f;
    }
}

void InputController::onLButtonUp(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, float x, float y) {
    if (!st.dragging) return;
    st.dragging = false;
    if (st.dragAccumDist < 6.0f && ptInRect(st.mapRect, x, y)) {
        MarkerRef picked = pickMarkerNearScreen(st, x, y, 20.0f);
        if (picked.valid()) {
            st.selectedMarker = picked;
            st.detailScroll = 0.0f;
        } else {
            st.selectedMarker = {};
        }
    }
}

void InputController::onLButtonDblClick(OverlayAppState& st, float x, float y) {
    if (!ptInRect(st.mapRect, x, y)) return;
    MarkerRef picked = pickMarkerNearScreen(st, x, y, 20.0f);
    if (picked.valid()) {
        st.selectedMarker = picked;
        bool c = st.data.toggleCollected(picked);
        st.showToast(c
            ? tr(st, L"✓ Marked as collected (saved)", L"✓ 已标记为已收集（已保存）")
            : tr(st, L"Removed collected mark", L"已取消收集标记"));
    } else {
        // Double click empty map zooms in around cursor
        double tx = 0, ty = 0;
        st.screenToTile01(x, y, tx, ty);
        st.flyTo(tx, ty, std::min(16.0, st.zoom + 1.2));
    }
}

void InputController::onRButtonDown(OverlayAppState& st, SharedBridge& bridge, float x, float y) {
    if (!ptInRect(st.mapRect, x, y)) return;
    if (st.selectedMarker.valid() && ptInRect(st.detailRect, x, y)) return;

    MarkerRef picked = pickMarkerNearScreen(st, x, y, 20.0f);
    if (picked.valid()) {
        st.selectedMarker = picked;
        if (const Marker* m = st.data.getMarker(picked)) {
            double wx = 0, wy = 0;
            st.cfg.cal.tile01ToWorld(m->tx, m->ty, wx, wy);
            bridge.requestTeleport(wx, wy, m->title);
            st.showToast(std::wstring(tr(st, L"⚡ Quick Teleport: ", L"⚡ 右键快速传送: ")) + m->wtitle);
            if (m_onToggleBigMap) m_onToggleBigMap(false);
            return;
        }
    }

    // Right click empty spot: teleport to clicked world coordinate
    double tx = 0, ty = 0, wx = 0, wy = 0;
    st.screenToTile01(x, y, tx, ty);
    st.cfg.cal.tile01ToWorld(tx, ty, wx, wy);
    bridge.requestTeleport(wx, wy, isEn(st) ? "Map Pin" : "地图标定点");
    st.showToast(tr(st, L"⚡ Teleporting to clicked location...", L"⚡ 正在传送到点击位置..."));
    if (m_onToggleBigMap) m_onToggleBigMap(false);
}

void InputController::onMouseWheel(OverlayAppState& st, float x, float y, int delta) {
    st.usingGamepad = false;
    float notches = static_cast<float>(delta) / 120.0f;

    if (st.selectedMarker.valid() && ptInRect(st.detailRect, x, y)) {
        st.detailScroll = std::max(0.0f, st.detailScroll - notches * 44.0f);
        return;
    }

    if (!st.sidebarCollapsed && ptInRect(st.sidebarRect, x, y)) {
        st.sidebarScroll = std::clamp(st.sidebarScroll - notches * 68.0f, 0.0f, std::max(0.0f, st.sidebarMaxScroll));
        return;
    }

    if (ptInRect(st.mapRect, x, y)) {
        // Zoom around cursor position (keep world point under cursor stationary)
        st.smoothFly = false;
        double beforeTx = 0.0, beforeTy = 0.0;
        st.screenToTile01(x, y, beforeTx, beforeTy);
        st.zoom = std::clamp(st.zoom + notches * 0.45, 9.2, 16.0);
        double afterTx = 0.0, afterTy = 0.0;
        st.screenToTile01(x, y, afterTx, afterTy);
        st.camTx = std::clamp(st.camTx + (beforeTx - afterTx), 0.02, 0.98);
        st.camTy = std::clamp(st.camTy + (beforeTy - afterTy), 0.02, 0.98);
    }
}

void InputController::onKeyDown(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, WPARAM vk) {
    st.usingGamepad = false;

    if (st.searchFocused) {
        if (vk == VK_ESCAPE) {
            st.searchFocused = false;
            return;
        }
        if (vk == VK_RETURN) {
            st.searchFocused = false;
            if (!st.searchResults.empty()) {
                activateSidebarRow(st, 0, false);
            }
            return;
        }
        if (vk == VK_BACK && !st.searchW.empty()) {
            st.searchW.pop_back();
            st.searchDirty = true;
            st.sidebarScroll = 0.0f;
            return;
        }
        if (vk == 'V' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            if (OpenClipboard(nullptr)) {
                if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                    if (const wchar_t* txt = static_cast<const wchar_t*>(GlobalLock(h))) {
                        for (const wchar_t* p = txt; *p && st.searchW.size() < 48; ++p) {
                            if (*p >= 32 && *p != 127) st.searchW.push_back(*p);
                        }
                        GlobalUnlock(h);
                        st.searchDirty = true;
                        st.sidebarScroll = 0.0f;
                    }
                }
                CloseClipboard();
            }
            return;
        }
        return;
    }

    if (vk == VK_ESCAPE || (st.cfg.bigMapKey != 0 && vk == st.cfg.bigMapKey)) {
        if (vk == VK_ESCAPE && st.selectedMarker.valid()) {
            st.selectedMarker = {};
            return;
        }
        if (m_onToggleBigMap) m_onToggleBigMap(false);
        return;
    }

    if (st.cfg.minimapKey != 0 && vk == st.cfg.minimapKey) {
        executeButton(st, bridge, tel, BTN_MINIMAP_TOGGLE);
        return;
    }

    if (vk == VK_SPACE) {
        executeButton(st, bridge, tel, BTN_RECENTER);
    } else if (vk == 'T') {
        executeButton(st, bridge, tel, BTN_THEME_TOGGLE);
    } else if (vk == VK_TAB) {
        int next = (static_cast<int>(st.cfg.source) + 1) % 3;
        executeButton(st, bridge, tel, BTN_SRC_GAMERSKY + next);
    } else if (vk == VK_OEM_2 || (vk == 'F' && (GetKeyState(VK_CONTROL) & 0x8000))) {
        st.sidebarCollapsed = false;
        st.searchFocused = true;
        st.focus = UiFocus::Sidebar;
    } else if (vk == 'H') {
        executeButton(st, bridge, tel, BTN_HIDE_COLLECTED);
    } else if (vk == 'C' && st.selectedMarker.valid()) {
        executeButton(st, bridge, tel, BTN_DETAIL_COLLECT);
    } else if (vk == 'G' && st.selectedMarker.valid()) {
        executeButton(st, bridge, tel, BTN_DETAIL_TELEPORT);
    } else if (vk == VK_OEM_PLUS || vk == VK_ADD) {
        st.zoom = std::clamp(st.zoom + 0.5, 9.2, 16.0);
    } else if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) {
        st.zoom = std::clamp(st.zoom - 0.5, 9.2, 16.0);
    }
}

void InputController::onChar(OverlayAppState& st, wchar_t ch) {
    if (!st.searchFocused) return;
    if (ch < 32 || ch == 127) return;
    if (st.searchW.size() < 48) {
        st.searchW.push_back(ch);
        st.searchDirty = true;
        st.sidebarScroll = 0.0f;
    }
}

}  // namespace lmap
