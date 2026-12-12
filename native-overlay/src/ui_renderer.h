#pragma once
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include "app_state.h"
#include "tile_manager.h"

namespace lmap {

class UiRenderer {
public:
    bool init(ID2D1Factory1* d2dFactory, ID2D1DeviceContext* dc);
    void shutdown();

    void render(ID2D1DeviceContext* dc, OverlayAppState& st, IconAtlasManager& icons,
                const PlayerTelemetry& tel, float viewW, float viewH);

private:
    void renderNativeMapPins(ID2D1DeviceContext* dc, OverlayAppState& st, IconAtlasManager& icons,
                             const PlayerTelemetry& tel);
    void renderNativeMapBanner(ID2D1DeviceContext* dc, OverlayAppState& st);
    void renderControlMenu(ID2D1DeviceContext* dc, OverlayAppState& st, IconAtlasManager& icons,
                           const PlayerTelemetry& tel);
    void renderDetailCard(ID2D1DeviceContext* dc, OverlayAppState& st, IconAtlasManager& icons,
                          const PlayerTelemetry& tel);
    void renderNearbyHud(ID2D1DeviceContext* dc, OverlayAppState& st, IconAtlasManager& icons,
                         const PlayerTelemetry& tel);
    void renderToast(ID2D1DeviceContext* dc, const OverlayAppState& st);

    void renderMarkerIcon(ID2D1DeviceContext* dc, IconAtlasManager& icons, MapSource src,
                          const Category* cat, float x, float y, float radius,
                          bool collected, bool highlighted, float alpha = 1.0f);
    void drawPillButton(ID2D1DeviceContext* dc, OverlayAppState& st, int btnId,
                        const D2D1_RECT_F& r, const std::wstring& label,
                        bool active, bool hovered, uint32_t accentRgb = 0x38E8FF);

    static D2D1_COLOR_F rgba(uint32_t rgb, float a = 1.0f);

    Microsoft::WRL::ComPtr<ID2D1Factory1> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwrite;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontBody;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontBodyCenter;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontSmall;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontSmallCenter;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontDesc;

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;
};

}  // namespace lmap
