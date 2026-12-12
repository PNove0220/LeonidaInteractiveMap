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

    void render(ID2D1DeviceContext* dc, OverlayAppState& st, TileManager& tiles,
                const PlayerTelemetry& tel, float viewW, float viewH);

private:
    void renderMinimap(ID2D1DeviceContext* dc, OverlayAppState& st, TileManager& tiles,
                       const PlayerTelemetry& tel);
    void renderBigMap(ID2D1DeviceContext* dc, OverlayAppState& st, TileManager& tiles,
                      const PlayerTelemetry& tel);

    void renderMapTiles(ID2D1DeviceContext* dc, TileManager& tiles, MapTheme theme, bool allowOnline,
                        double camTx, double camTy, double zoom, const D2D1_RECT_F& rect);
    void renderBigMapMarkers(ID2D1DeviceContext* dc, OverlayAppState& st, TileManager& tiles,
                             const PlayerTelemetry& tel);
    void renderTopBar(ID2D1DeviceContext* dc, OverlayAppState& st);
    void renderSidebar(ID2D1DeviceContext* dc, OverlayAppState& st, TileManager& tiles,
                       const PlayerTelemetry& tel);
    void renderDetailCard(ID2D1DeviceContext* dc, OverlayAppState& st, TileManager& tiles,
                          const PlayerTelemetry& tel);
    void renderBottomBar(ID2D1DeviceContext* dc, OverlayAppState& st);
    void renderPlayerArrow(ID2D1DeviceContext* dc, float x, float y, float cwRad, float size);
    void renderMarkerIcon(ID2D1DeviceContext* dc, TileManager& tiles, MapSource src,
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
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontRegion;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontDesc;

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> m_dashedStroke;
    Microsoft::WRL::ComPtr<ID2D1Layer> m_clipLayer;
};

}  // namespace lmap
