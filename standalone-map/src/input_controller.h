#pragma once
#include <windows.h>
#include <functional>
#include "app_state.h"

namespace lmap {

class InputController {
public:
    using ToggleBigMapFn = std::function<void(bool open)>;

    void setCallbacks(ToggleBigMapFn onToggleBigMap) {
        m_onToggleBigMap = std::move(onToggleBigMap);
    }

    // Per-frame update: handles smooth camera fly, gamepad global combos, & gamepad big-map controls
    void updateFrame(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, double dt);

    // Win32 message handlers (only active when Big Map is open & receiving input)
    void onMouseMove(OverlayAppState& st, float x, float y);
    void onLButtonDown(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, float x, float y);
    void onLButtonUp(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, float x, float y);
    void onLButtonDblClick(OverlayAppState& st, float x, float y);
    void onRButtonDown(OverlayAppState& st, SharedBridge& bridge, float x, float y);
    void onMouseWheel(OverlayAppState& st, float x, float y, int delta);
    void onKeyDown(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, WPARAM vk);
    void onChar(OverlayAppState& st, wchar_t ch);

    MarkerRef pickMarkerNearScreen(const OverlayAppState& st, float sx, float sy, float radiusDip) const;

private:
    void executeButton(OverlayAppState& st, SharedBridge& bridge, const PlayerTelemetry& tel, int btnId);
    void activateSidebarRow(OverlayAppState& st, int rowIdx, bool toggleCheckbox);
    void snapDirectionalMarker(OverlayAppState& st, float dirX, float dirY);
    void ensureSidebarCursorVisible(OverlayAppState& st);
    void teleportToMarkerOrCrosshair(OverlayAppState& st, SharedBridge& bridge);

    ToggleBigMapFn m_onToggleBigMap;

    // Gamepad edge-detection & D-pad repeat state
    WORD m_prevButtons = 0;
    bool m_prevBigCombo = false;
    bool m_prevMiniCombo = false;
    bool m_prevCycleCombo = false;
    double m_dpadRepeatTimer = 0.0;
    WORD m_dpadHeldBit = 0;

    // Keyboard edge-detection fallback when overlay isn't foreground
    bool m_prevBigKey = false;
    bool m_prevMiniKey = false;
};

}  // namespace lmap
