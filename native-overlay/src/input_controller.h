#pragma once
#include <windows.h>
#include <functional>
#include "app_state.h"

namespace lmap {

class InputController {
public:
    using ToggleMenuFn = std::function<void(bool open)>;

    void setCallbacks(ToggleMenuFn onToggleMenu) {
        m_onToggleMenu = std::move(onToggleMenu);
    }

    // Per-frame update: tracks OS cursor hover over native map & keyboard hotkeys
    void updateFrame(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel,
                     HWND gameHwnd, float dpi, double dt);

    // Win32 handlers (active while Control Menu is open)
    void onMouseMove(OverlayAppState& st, float x, float y);
    void onLButtonDown(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, float x, float y);
    void onMouseWheel(OverlayAppState& st, float x, float y, int delta);
    void onKeyDown(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, WPARAM vk);
    void onChar(OverlayAppState& st, wchar_t ch);

private:
    MarkerRef pickProjectedPinNear(const OverlayAppState& st, float sx, float sy, float radiusDip) const;
    void executeButton(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, int btnId, int dir = 1);
    void activateMenuRow(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, int rowIdx, bool toggleGroupBox, int dir = 1);
    void nudgeSyncDelay(OverlayAppState& st, int steps);
    void performQuickCollect(OverlayAppState& st);
    void performQuickTeleport(OverlayAppState& st, SharedBridge& bridge);

    ToggleMenuFn m_onToggleMenu;

    bool m_prevMenuKey = false;
    bool m_prevOverlayKey = false;
    bool m_prevCollectKey = false;
    bool m_prevTeleportKey = false;
    bool m_prevSyncMinusKey = false;
    bool m_prevSyncPlusKey = false;
    double m_vhDebounceMenu = 0.0;
    double m_vhDebounceOverlay = 0.0;
    double m_vhDebounceCollect = 0.0;
    double m_vhDebounceTeleport = 0.0;
    double m_vhDebounceSync = 0.0;
};

}  // namespace lmap
