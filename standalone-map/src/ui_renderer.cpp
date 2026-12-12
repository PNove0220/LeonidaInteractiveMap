#include "ui_renderer.h"
#include "vicehook_dyn.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace lmap {

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kSidebarRowH = 30.0f;

bool ptIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

inline bool isEn(const OverlayAppState& st) {
    return st.cfg.uiLanguage == UiLanguage::En;
}

inline const wchar_t* tr(const OverlayAppState& st, const wchar_t* en, const wchar_t* zh) {
    return isEn(st) ? en : zh;
}

std::wstring formatDist(double meters) {
    wchar_t buf[64];
    if (meters >= 1000.0) {
        std::swprintf(buf, 64, L"%.2f km", meters / 1000.0);
    } else {
        std::swprintf(buf, 64, L"%.0f m", meters);
    }
    return buf;
}
}  // namespace

D2D1_COLOR_F UiRenderer::rgba(uint32_t rgb, float a) {
    return D2D1::ColorF(
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
        a
    );
}

bool UiRenderer::init(ID2D1Factory1* d2dFactory, ID2D1DeviceContext* dc) {
    shutdown();
    m_d2dFactory = d2dFactory;
    if (!d2dFactory || !dc) return false;

    HRESULT hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                     reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf()));
    if (FAILED(hr)) return false;

    auto mkFont = [&](float size, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align,
                      DWRITE_PARAGRAPH_ALIGNMENT valign, bool wrap,
                      Microsoft::WRL::ComPtr<IDWriteTextFormat>& out) {
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, weight,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                   size, L"", &out);
        if (out) {
            out->SetTextAlignment(align);
            out->SetParagraphAlignment(valign);
            out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            if (!wrap) out->SetTrimming(&trim, nullptr);
        }
    };

    mkFont(16.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fontTitle);
    mkFont(13.0f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fontBody);
    mkFont(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fontBodyCenter);
    mkFont(11.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fontSmall);
    mkFont(11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fontSmallCenter);
    mkFont(13.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fontRegion);
    mkFont(12.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true, m_fontDesc);

    dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &m_brush);
    float dashes[] = {5.0f, 4.0f};
    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_CUSTOM, 0.0f);
    d2dFactory->CreateStrokeStyle(sp, dashes, 2, &m_dashedStroke);
    dc->CreateLayer(nullptr, &m_clipLayer);
    return (m_brush != nullptr);
}

void UiRenderer::shutdown() {
    m_clipLayer.Reset();
    m_dashedStroke.Reset();
    m_brush.Reset();
    m_fontTitle.Reset();
    m_fontBody.Reset();
    m_fontBodyCenter.Reset();
    m_fontSmall.Reset();
    m_fontSmallCenter.Reset();
    m_fontRegion.Reset();
    m_fontDesc.Reset();
    m_dwrite.Reset();
    m_d2dFactory.Reset();
}

void UiRenderer::render(ID2D1DeviceContext* dc, OverlayAppState& st, TileManager& tiles,
                        const PlayerTelemetry& tel, float viewW, float viewH) {
    st.viewW = viewW;
    st.viewH = viewH;
    st.buttons.clear();

    dc->BeginDraw();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));  // 100% transparent outside our HUD elements

    if (!tel.screenFadedOut) {
        if (st.bigMapOpen) {
            renderBigMap(dc, st, tiles, tel);
        } else if (st.cfg.minimapEnabled) {
            renderMinimap(dc, st, tiles, tel);
        }
    }

    dc->EndDraw();
}

void UiRenderer::renderMapTiles(ID2D1DeviceContext* dc, TileManager& tiles, MapTheme theme, bool allowOnline,
                                double camTx, double camTy, double zoom, const D2D1_RECT_F& rect) {
    // Ocean fill color matching Day / Night tileset
    m_brush->SetColor(theme == MapTheme::Day ? rgba(0x2F90B0, 1.0f) : rgba(0x272963, 1.0f));
    dc->FillRectangle(rect, m_brush.Get());

    double scale = 256.0 * std::pow(2.0, zoom - 8.0);
    float cx = (rect.left + rect.right) * 0.5f;
    float cy = (rect.top + rect.bottom) * 0.5f;

    // 1. Always draw full bundled 4096x4096 base map immediately (zero blank tiles / zero flicker)
    if (ID2D1Bitmap* base = tiles.baseMap(theme)) {
        D2D1_RECT_F dst = D2D1::RectF(
            static_cast<float>(cx + (0.0 - camTx) * scale),
            static_cast<float>(cy + (0.0 - camTy) * scale),
            static_cast<float>(cx + (1.0 - camTx) * scale),
            static_cast<float>(cy + (1.0 - camTy) * scale)
        );
        dc->DrawBitmap(base, dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    // 2. When zoomed beyond z=12, stream & composite crisp 256x256 HD tiles (z=13..15)
    int tileZ = std::clamp(static_cast<int>(std::floor(zoom + 0.35)), 12, 15);
    if (tileZ >= 13) {
        tiles.setOnlineEnabled(allowOnline);
        int n = 1 << (tileZ - 8);
        int baseIdx = 127 * n;

        double visMinTx = camTx + (rect.left - cx) / scale;
        double visMaxTx = camTx + (rect.right - cx) / scale;
        double visMinTy = camTy + (rect.top - cy) / scale;
        double visMaxTy = camTy + (rect.bottom - cy) / scale;

        int ix0 = std::clamp(static_cast<int>(std::floor(visMinTx * n)), 0, n - 1);
        int ix1 = std::clamp(static_cast<int>(std::floor(visMaxTx * n)), 0, n - 1);
        int iy0 = std::clamp(static_cast<int>(std::floor(visMinTy * n)), 0, n - 1);
        int iy1 = std::clamp(static_cast<int>(std::floor(visMaxTy * n)), 0, n - 1);

        // Safety cap so we never enqueue > 36 tiles on a single frame
        if ((ix1 - ix0 + 1) * (iy1 - iy0 + 1) <= 42) {
            for (int iy = iy0; iy <= iy1; ++iy) {
                for (int ix = ix0; ix <= ix1; ++ix) {
                    ID2D1Bitmap* tb = tiles.getOrRequestTile(theme, tileZ, baseIdx + ix, baseIdx + iy);
                    if (tb) {
                        double t0x = static_cast<double>(ix) / n;
                        double t0y = static_cast<double>(iy) / n;
                        double t1x = static_cast<double>(ix + 1) / n;
                        double t1y = static_cast<double>(iy + 1) / n;
                        D2D1_RECT_F dst = D2D1::RectF(
                            static_cast<float>(cx + (t0x - camTx) * scale) - 0.5f,
                            static_cast<float>(cy + (t0y - camTy) * scale) - 0.5f,
                            static_cast<float>(cx + (t1x - camTx) * scale) + 0.5f,
                            static_cast<float>(cy + (t1y - camTy) * scale) + 0.5f
                        );
                        dc->DrawBitmap(tb, dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    }
                }
            }
        }
    }
}

void UiRenderer::renderPlayerArrow(ID2D1DeviceContext* dc, float x, float y, float cwRad, float size) {
    D2D1_MATRIX_3X2_F saved;
    dc->GetTransform(&saved);

    // Subtle pulsing outer halo
    m_brush->SetColor(rgba(0x38E8FF, 0.22f));
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), size * 1.45f, size * 1.45f), m_brush.Get());

    float deg = cwRad * (180.0f / kPi);
    dc->SetTransform(D2D1::Matrix3x2F::Rotation(deg, D2D1::Point2F(x, y)) * saved);

    // Build crisp navigation chevron geometry
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&geo))) {
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(geo->Open(&sink))) {
            sink->BeginFigure(D2D1::Point2F(x, y - size), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(x + size * 0.72f, y + size * 0.78f));
            sink->AddLine(D2D1::Point2F(x, y + size * 0.36f));
            sink->AddLine(D2D1::Point2F(x - size * 0.72f, y + size * 0.78f));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();

            m_brush->SetColor(rgba(0x091118, 0.90f));
            dc->DrawGeometry(geo.Get(), m_brush.Get(), 3.2f);
            m_brush->SetColor(rgba(0x38E8FF, 1.0f));
            dc->FillGeometry(geo.Get(), m_brush.Get());
            m_brush->SetColor(rgba(0xFFFFFF, 0.95f));
            dc->DrawGeometry(geo.Get(), m_brush.Get(), 1.2f);
        }
    }
    dc->SetTransform(saved);
}

void UiRenderer::renderMarkerIcon(ID2D1DeviceContext* dc, TileManager& tiles, MapSource src,
                                  const Category* cat, float x, float y, float radius,
                                  bool collected, bool highlighted, float alpha) {
    float effAlpha = (collected ? 0.38f : 1.0f) * alpha;
    uint32_t col = cat ? cat->rgb : 0x38E8FF;

    if (highlighted) {
        m_brush->SetColor(rgba(0xFF4DA6, 0.35f * alpha));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius + 7.0f, radius + 7.0f), m_brush.Get());
        m_brush->SetColor(rgba(0x38E8FF, 0.95f * alpha));
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius + 4.0f, radius + 4.0f), m_brush.Get(), 2.2f);
    }

    ID2D1Bitmap* atlas = (src == MapSource::MapGenie) ? tiles.mapgenieAtlas() : tiles.gamerskyAtlas();
    if (atlas && cat && cat->iconRect.valid()) {
        // Dark circular backing so icons pop cleanly over both Day and Night maps
        m_brush->SetColor(rgba(0x0D111A, 0.80f * effAlpha));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius + 1.5f, radius + 1.5f), m_brush.Get());
        m_brush->SetColor(rgba(col, 0.85f * effAlpha));
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius + 1.5f, radius + 1.5f), m_brush.Get(), 1.2f);

        D2D1_RECT_F srcR = D2D1::RectF(
            static_cast<float>(cat->iconRect.x),
            static_cast<float>(cat->iconRect.y),
            static_cast<float>(cat->iconRect.x + cat->iconRect.w),
            static_cast<float>(cat->iconRect.y + cat->iconRect.h)
        );
        float iconR = radius * 0.92f;
        D2D1_RECT_F dstR = D2D1::RectF(x - iconR, y - iconR, x + iconR, y + iconR);
        dc->DrawBitmap(atlas, dstR, effAlpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, srcR);
    } else {
        m_brush->SetColor(rgba(0x0B0E14, 0.85f * effAlpha));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius + 1.5f, radius + 1.5f), m_brush.Get());
        m_brush->SetColor(rgba(col, effAlpha));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius * 0.78f, radius * 0.78f), m_brush.Get());
    }

    if (collected) {
        // Tiny green check badge on top-right
        float bx = x + radius * 0.72f;
        float by = y - radius * 0.72f;
        m_brush->SetColor(rgba(0x28D17C, 0.95f * alpha));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, by), 4.5f, 4.5f), m_brush.Get());
        m_brush->SetColor(rgba(0xFFFFFF, 0.95f * alpha));
        dc->DrawLine(D2D1::Point2F(bx - 2.0f, by), D2D1::Point2F(bx - 0.3f, by + 1.8f), m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(bx - 0.3f, by + 1.8f), D2D1::Point2F(bx + 2.4f, by - 1.8f), m_brush.Get(), 1.4f);
    }
}

void UiRenderer::renderMinimap(ID2D1DeviceContext* dc, OverlayAppState& st, TileManager& tiles,
                               const PlayerTelemetry& tel) {
    float sz = st.cfg.minimapSize;
    float margin = 22.0f;
    float footerH = 26.0f;
    float left = 0.0f, top = 0.0f;

    switch (st.cfg.minimapCorner) {
        case MinimapCorner::TopLeft:
            left = margin; top = margin; break;
        case MinimapCorner::BottomRight:
            left = st.viewW - sz - margin; top = st.viewH - sz - footerH - margin; break;
        case MinimapCorner::BottomLeft:
            left = margin; top = st.viewH - sz - footerH - margin; break;
        case MinimapCorner::TopRight:
        default:
            left = st.viewW - sz - margin; top = margin; break;
    }

    D2D1_RECT_F frameR = D2D1::RectF(left, top, left + sz, top + sz + footerH);
    D2D1_RECT_F mapR   = D2D1::RectF(left + 3.0f, top + 3.0f, left + sz - 3.0f, top + sz - 3.0f);
    float op = st.cfg.minimapOpacity;

    // Outer glass container
    D2D1_ROUNDED_RECT outerRR = D2D1::RoundedRect(frameR, 12.0f, 12.0f);
    m_brush->SetColor(rgba(0x0B0F18, 0.84f * op));
    dc->FillRoundedRectangle(outerRR, m_brush.Get());

    // Determine player tile position & heading
    double ptx = st.camTx, pty = st.camTy;
    if (tel.valid) {
        st.cfg.cal.worldToTile01(tel.wx, tel.wy, ptx, pty);
    }
    float playerCw = gtaHeadingToScreenCwRad(tel.pedHeadingRad);
    float camCw    = gtaHeadingToScreenCwRad(tel.camHeadingRad);
    float mapRotRad = st.cfg.minimapRotate ? -camCw : 0.0f;  // rotate map opposite camera yaw so forward is UP
    float mcx = (mapR.left + mapR.right) * 0.5f;
    float mcy = (mapR.top + mapR.bottom) * 0.5f;
    double mZoom = st.cfg.minimapZoom;
    double scale = 256.0 * std::pow(2.0, mZoom - 8.0);

    // Clip to rounded map rectangle with optional opacity
    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> clipGeo;
    m_d2dFactory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(mapR, 9.0f, 9.0f), &clipGeo);
    D2D1_LAYER_PARAMETERS lp = D2D1::LayerParameters(
        mapR, clipGeo.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
        D2D1::Matrix3x2F::Identity(), op, nullptr, D2D1_LAYER_OPTIONS_NONE);
    dc->PushLayer(lp, m_clipLayer.Get());

    // Draw rotated or north-up map tiles (expand rect by sqrt(2) so corners never show empty during rotation)
    D2D1_MATRIX_3X2_F rotMat = D2D1::Matrix3x2F::Rotation(mapRotRad * (180.0f / kPi), D2D1::Point2F(mcx, mcy));
    dc->SetTransform(rotMat);
    float pad = sz * 0.28f;
    D2D1_RECT_F expR = D2D1::RectF(mapR.left - pad, mapR.top - pad, mapR.right + pad, mapR.bottom + pad);
    renderMapTiles(dc, tiles, st.cfg.theme, st.cfg.onlineHdTiles, ptx, pty, mZoom, expR);
    dc->SetTransform(D2D1::Matrix3x2F::Identity());

    // Helper: tile01 -> rotated minimap screen point
    float cosR = std::cos(mapRotRad);
    float sinR = std::sin(mapRotRad);
    auto toMiniScreen = [&](double tx, double ty, float& sx, float& sy) {
        float dx = static_cast<float>((tx - ptx) * scale);
        float dy = static_cast<float>((ty - pty) * scale);
        sx = mcx + dx * cosR - dy * sinR;
        sy = mcy + dx * sinR + dy * cosR;
    };

    // Query nearby visible markers within radar radius
    double halfSpan = (sz * 0.78) / scale;
    int nearbyUncollected = 0;
    std::vector<int> indices;
    auto drawMiniDs = [&](const Dataset& ds) {
        if (!ds.loaded) return;
        ds.queryRect(ptx - halfSpan, pty - halfSpan, ptx + halfSpan, pty + halfSpan, indices);
        int drawn = 0;
        for (int idx : indices) {
            const auto& m = ds.markers[idx];
            if (m.catIndex >= 0 && !ds.categories[m.catIndex].enabled) continue;
            bool coll = st.data.progress.isCollected(m.progressKey);
            if (st.cfg.hideCollected && coll) continue;
            if (!coll) ++nearbyUncollected;
            if (drawn > 80) continue;
            float sx = 0, sy = 0;
            toMiniScreen(m.tx, m.ty, sx, sy);
            if (sx < mapR.left - 12 || sx > mapR.right + 12 || sy < mapR.top - 12 || sy > mapR.bottom + 12) continue;
            const Category* cat = (m.catIndex >= 0) ? &ds.categories[m.catIndex] : nullptr;
            renderMarkerIcon(dc, tiles, ds.source, cat, sx, sy, 8.5f, coll, false, 1.0f);
            ++drawn;
        }
    };
    if (st.cfg.source == MapSource::Gamersky || st.cfg.source == MapSource::Both) drawMiniDs(st.data.gamersky);
    if (st.cfg.source == MapSource::MapGenie || st.cfg.source == MapSource::Both) drawMiniDs(st.data.mapgenie);

    // Draw GTA VI active GPS waypoint (or edge beacon if outside radar)
    if (tel.waypointActive) {
        double wtx = 0, wty = 0;
        st.cfg.cal.worldToTile01(tel.wpWx, tel.wpWy, wtx, wty);
        float wx = 0, wy = 0;
        toMiniScreen(wtx, wty, wx, wy);
        float edgeX = std::clamp(wx, mapR.left + 10.0f, mapR.right - 10.0f);
        float edgeY = std::clamp(wy, mapR.top + 10.0f, mapR.bottom - 10.0f);
        m_brush->SetColor(rgba(0xB44CFF, 0.95f));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(edgeX, edgeY), 6.0f, 6.0f), m_brush.Get());
        m_brush->SetColor(rgba(0xFFFFFF, 0.95f));
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(edgeX, edgeY), 6.0f, 6.0f), m_brush.Get(), 1.5f);
    }

    // Draw Player Arrow at minimap center
    float arrowAngle = st.cfg.minimapRotate ? (playerCw - camCw) : playerCw;
    renderPlayerArrow(dc, mcx, mcy, arrowAngle, 9.0f);

    // North ('N') compass badge on minimap rim
    {
        float nx = mcx + (0.0f * cosR - (-1.0f) * sinR) * (sz * 0.43f);
        float ny = mcy + (0.0f * sinR + (-1.0f) * cosR) * (sz * 0.43f);
        nx = std::clamp(nx, mapR.left + 14.0f, mapR.right - 14.0f);
        ny = std::clamp(ny, mapR.top + 14.0f, mapR.bottom - 14.0f);
        m_brush->SetColor(rgba(0x0D111A, 0.90f));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(nx, ny), 9.5f, 9.5f), m_brush.Get());
        m_brush->SetColor(rgba(0xFF4DA6, 0.95f));
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(nx, ny), 9.5f, 9.5f), m_brush.Get(), 1.2f);
        m_brush->SetColor(rgba(0xFFFFFF, 1.0f));
        D2D1_RECT_F nr = D2D1::RectF(nx - 9.0f, ny - 9.0f, nx + 9.0f, ny + 9.0f);
        dc->DrawText(L"N", 1, m_fontSmallCenter.Get(), nr, m_brush.Get());
    }

    dc->PopLayer();

    // Neon rim around minimap
    m_brush->SetColor(rgba(0x38E8FF, 0.65f * op));
    dc->DrawRoundedRectangle(outerRR, m_brush.Get(), 1.5f);

    // Footer status strip: coords + nearby count + toggle key
    wchar_t foot[128];
    if (isEn(st)) {
        if (tel.valid) {
            std::swprintf(foot, 128, L"X:%.0f Y:%.0f | Near %d | %s/LB+↓",
                          tel.wx, tel.wy, nearbyUncollected,
                          MapDataStore::utf8ToWide(st.cfg.bigMapKeyName).c_str());
        } else {
            std::swprintf(foot, 128, L"Waiting for game... | %s/LB+↓ Map",
                          MapDataStore::utf8ToWide(st.cfg.bigMapKeyName).c_str());
        }
    } else {
        if (tel.valid) {
            std::swprintf(foot, 128, L"X:%.0f Y:%.0f  |  附近 %d  |  %s / LB+↓",
                          tel.wx, tel.wy, nearbyUncollected,
                          MapDataStore::utf8ToWide(st.cfg.bigMapKeyName).c_str());
        } else {
            std::swprintf(foot, 128, L"等待进入游戏...  |  %s / LB+↓ 大地图",
                          MapDataStore::utf8ToWide(st.cfg.bigMapKeyName).c_str());
        }
    }
    D2D1_RECT_F footR = D2D1::RectF(left + 8.0f, top + sz, left + sz - 8.0f, top + sz + footerH);
    m_brush->SetColor(rgba(0xCFE8FF, 0.92f * op));
    dc->DrawText(foot, static_cast<UINT32>(std::wcslen(foot)), m_fontSmall.Get(), footR, m_brush.Get());
}

void UiRenderer::drawPillButton(ID2D1DeviceContext* dc, OverlayAppState& st, int btnId,
                                const D2D1_RECT_F& r, const std::wstring& label,
                                bool active, bool hovered, uint32_t accentRgb) {
    st.buttons.push_back({btnId, r});
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 6.0f, 6.0f);
    if (active) {
        m_brush->SetColor(rgba(accentRgb, hovered ? 0.34f : 0.24f));
    } else {
        m_brush->SetColor(rgba(hovered ? 0x263147 : 0x171E2E, 0.92f));
    }
    dc->FillRoundedRectangle(rr, m_brush.Get());

    m_brush->SetColor(active ? rgba(accentRgb, 0.95f) : rgba(hovered ? 0x6D83AA : 0x2E3A52, 0.90f));
    dc->DrawRoundedRectangle(rr, m_brush.Get(), active ? 1.4f : 1.0f);

    m_brush->SetColor(active ? rgba(0xFFFFFF, 1.0f) : rgba(0xC8D6EA, 0.95f));
    dc->DrawText(label.c_str(), static_cast<UINT32>(label.size()), m_fontSmallCenter.Get(), r, m_brush.Get());
}

void UiRenderer::renderBigMap(ID2D1DeviceContext* dc, OverlayAppState& st, TileManager& tiles,
                              const PlayerTelemetry& tel) {
    float op = st.cfg.bigMapOpacity;

    // Translucent backdrop dimming the live game slightly
    m_brush->SetColor(rgba(0x05080F, 0.48f * op));
    dc->FillRectangle(D2D1::RectF(0, 0, st.viewW, st.viewH), m_brush.Get());

    float padX = std::max(24.0f, st.viewW * 0.03f);
    float padY = std::max(20.0f, st.viewH * 0.035f);
    st.modalRect = D2D1::RectF(padX, padY, st.viewW - padX, st.viewH - padY);

    float topH = 48.0f;
    float botH = 34.0f;
    float sideW = st.sidebarCollapsed ? 0.0f : std::clamp(st.viewW * 0.20f, 290.0f, 360.0f);

    st.topBarRect    = D2D1::RectF(st.modalRect.left, st.modalRect.top, st.modalRect.right, st.modalRect.top + topH);
    st.bottomBarRect = D2D1::RectF(st.modalRect.left, st.modalRect.bottom - botH, st.modalRect.right, st.modalRect.bottom);
    st.sidebarRect   = D2D1::RectF(st.modalRect.left, st.topBarRect.bottom, st.modalRect.left + sideW, st.bottomBarRect.top);
    st.mapRect       = D2D1::RectF(st.sidebarRect.right, st.topBarRect.bottom, st.modalRect.right, st.bottomBarRect.top);

    // Modal outer frame
    D2D1_ROUNDED_RECT modalRR = D2D1::RoundedRect(st.modalRect, 12.0f, 12.0f);
    m_brush->SetColor(rgba(0x0C101A, 0.94f * op));
    dc->FillRoundedRectangle(modalRR, m_brush.Get());

    // 1. Map Canvas (clipped strictly inside mapRect)
    dc->PushAxisAlignedClip(st.mapRect, D2D1_ANTIALIAS_MODE_ALIASED);
    renderMapTiles(dc, tiles, st.cfg.theme, st.cfg.onlineHdTiles, st.camTx, st.camTy, st.zoom, st.mapRect);
    renderBigMapMarkers(dc, st, tiles, tel);
    dc->PopAxisAlignedClip();

    // Subtle focus rim around Map Canvas if gamepad is controlling map
    if (st.usingGamepad && st.focus == UiFocus::MapCanvas) {
        m_brush->SetColor(rgba(0x38E8FF, 0.55f));
        dc->DrawRectangle(st.mapRect, m_brush.Get(), 2.0f);
    }

    // 2. Top bar, Sidebar, Detail Card, Bottom prompt bar
    renderTopBar(dc, st);
    if (!st.sidebarCollapsed) {
        renderSidebar(dc, st, tiles, tel);
    }
    if (st.selectedMarker.valid()) {
        renderDetailCard(dc, st, tiles, tel);
    }
    renderBottomBar(dc, st);

    // 3. Toast notification pill at top center of map canvas
    if (st.toastTimer > 0.0 && !st.toastText.empty()) {
        float tw = std::clamp(static_cast<float>(st.toastText.size()) * 14.0f + 44.0f, 180.0f, 520.0f);
        float tx = (st.mapRect.left + st.mapRect.right) * 0.5f - tw * 0.5f;
        float ty = st.mapRect.top + 16.0f;
        D2D1_RECT_F tr = D2D1::RectF(tx, ty, tx + tw, ty + 34.0f);
        D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(tr, 17.0f, 17.0f);
        float a = static_cast<float>(std::min(1.0, st.toastTimer * 2.0));
        m_brush->SetColor(rgba(0x11192A, 0.94f * a));
        dc->FillRoundedRectangle(trr, m_brush.Get());
        m_brush->SetColor(rgba(0x38E8FF, 0.90f * a));
        dc->DrawRoundedRectangle(trr, m_brush.Get(), 1.4f);
        m_brush->SetColor(rgba(0xFFFFFF, a));
        dc->DrawText(st.toastText.c_str(), static_cast<UINT32>(st.toastText.size()),
                     m_fontBodyCenter.Get(), tr, m_brush.Get());
    }

    // Outer neon border
    m_brush->SetColor(rgba(0x38E8FF, 0.65f));
    dc->DrawRoundedRectangle(modalRR, m_brush.Get(), 1.6f);
}

void UiRenderer::renderBigMapMarkers(ID2D1DeviceContext* dc, OverlayAppState& st, TileManager& tiles,
                                     const PlayerTelemetry& tel) {
    // 1. Region labels (shown cleanly at mid zoom levels)
    if (st.cfg.showRegions && st.zoom >= 10.2 && st.zoom <= 13.8) {
        const auto& regDs = (st.cfg.source == MapSource::MapGenie) ? st.data.mapgenie : st.data.gamersky;
        const auto& regs = regDs.regions.empty() ? st.data.mapgenie.regions : regDs.regions;
        for (const auto& r : regs) {
            float sx = 0, sy = 0;
            st.tile01ToScreen(r.tx, r.ty, sx, sy);
            if (sx < st.mapRect.left - 80 || sx > st.mapRect.right + 80 ||
                sy < st.mapRect.top - 20 || sy > st.mapRect.bottom + 20) continue;
            D2D1_RECT_F tr = D2D1::RectF(sx - 95.0f, sy - 11.0f, sx + 95.0f, sy + 11.0f);
            // Shadow
            m_brush->SetColor(rgba(0x06080E, 0.75f));
            dc->DrawText(r.wname.c_str(), static_cast<UINT32>(r.wname.size()), m_fontRegion.Get(),
                         D2D1::RectF(tr.left + 1.5f, tr.top + 1.5f, tr.right + 1.5f, tr.bottom + 1.5f), m_brush.Get());
            m_brush->SetColor(rgba(0xE8F6FF, 0.78f));
            dc->DrawText(r.wname.c_str(), static_cast<UINT32>(r.wname.size()), m_fontRegion.Get(), tr, m_brush.Get());
        }
    }

    // 2. Visible markers from spatial grid
    double minTx = 0, minTy = 0, maxTx = 0, maxTy = 0;
    st.screenToTile01(st.mapRect.left - 24.0f, st.mapRect.top - 24.0f, minTx, minTy);
    st.screenToTile01(st.mapRect.right + 24.0f, st.mapRect.bottom + 24.0f, maxTx, maxTy);

    float iconRadius = static_cast<float>(std::clamp(8.5 + (st.zoom - 10.5) * 1.4, 7.5, 14.5));
    std::vector<int> indices;

    auto drawDataset = [&](const Dataset& ds) {
        if (!ds.loaded) return;
        ds.queryRect(minTx, minTy, maxTx, maxTy, indices);
        for (int idx : indices) {
            const auto& m = ds.markers[idx];
            if (m.catIndex >= 0 && !ds.categories[m.catIndex].enabled) continue;
            bool coll = st.data.progress.isCollected(m.progressKey);
            if (st.cfg.hideCollected && coll) continue;

            MarkerRef ref{ds.source, idx};
            if (ref == st.selectedMarker || ref == st.hoveredMarker) continue;  // draw on top later

            float sx = 0, sy = 0;
            st.tile01ToScreen(m.tx, m.ty, sx, sy);
            const Category* cat = (m.catIndex >= 0) ? &ds.categories[m.catIndex] : nullptr;
            renderMarkerIcon(dc, tiles, ds.source, cat, sx, sy, iconRadius, coll, false);
        }
    };

    if (st.cfg.source == MapSource::Gamersky || st.cfg.source == MapSource::Both) drawDataset(st.data.gamersky);
    if (st.cfg.source == MapSource::MapGenie || st.cfg.source == MapSource::Both) drawDataset(st.data.mapgenie);

    // 3. Dashed distance line between player and selected marker
    if (tel.valid && st.selectedMarker.valid()) {
        if (const Marker* m = st.data.getMarker(st.selectedMarker)) {
            double ptx = 0, pty = 0;
            st.cfg.cal.worldToTile01(tel.wx, tel.wy, ptx, pty);
            float px = 0, py = 0, mx = 0, my = 0;
            st.tile01ToScreen(ptx, pty, px, py);
            st.tile01ToScreen(m->tx, m->ty, mx, my);
            m_brush->SetColor(rgba(0x38E8FF, 0.72f));
            dc->DrawLine(D2D1::Point2F(px, py), D2D1::Point2F(mx, my), m_brush.Get(), 2.0f, m_dashedStroke.Get());
        }
    }

    // 4. Hovered & Selected markers on top
    auto drawHighlighted = [&](const MarkerRef& ref, bool isSelected) {
        if (!ref.valid()) return;
        const Marker* m = st.data.getMarker(ref);
        if (!m) return;
        float sx = 0, sy = 0;
        st.tile01ToScreen(m->tx, m->ty, sx, sy);
        const Category* cat = st.data.getCategory(ref);
        renderMarkerIcon(dc, tiles, ref.source, cat, sx, sy, iconRadius + (isSelected ? 3.0f : 1.5f),
                         st.data.progress.isCollected(m->progressKey), true);

        // Tooltip pill above hovered marker
        if (!isSelected) {
            std::wstring tip = m->wtitle;
            if (cat && !cat->wname.empty()) tip = L"[" + cat->wname + L"] " + tip;
            float w = std::clamp(static_cast<float>(tip.size()) * 11.5f + 22.0f, 110.0f, 340.0f);
            D2D1_RECT_F tipR = D2D1::RectF(sx - w * 0.5f, sy - iconRadius - 32.0f, sx + w * 0.5f, sy - iconRadius - 8.0f);
            m_brush->SetColor(rgba(0x0B101B, 0.94f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(tipR, 5.0f, 5.0f), m_brush.Get());
            m_brush->SetColor(rgba(0x38E8FF, 0.85f));
            dc->DrawRoundedRectangle(D2D1::RoundedRect(tipR, 5.0f, 5.0f), m_brush.Get(), 1.0f);
            m_brush->SetColor(rgba(0xFFFFFF, 1.0f));
            dc->DrawText(tip.c_str(), static_cast<UINT32>(tip.size()), m_fontSmallCenter.Get(), tipR, m_brush.Get());
        }
    };
    if (st.hoveredMarker != st.selectedMarker) drawHighlighted(st.hoveredMarker, false);
    drawHighlighted(st.selectedMarker, true);

    // 5. Game GPS Waypoint
    if (tel.waypointActive) {
        double wtx = 0, wty = 0;
        st.cfg.cal.worldToTile01(tel.wpWx, tel.wpWy, wtx, wty);
        float wx = 0, wy = 0;
        st.tile01ToScreen(wtx, wty, wx, wy);
        m_brush->SetColor(rgba(0xB44CFF, 0.95f));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(wx, wy), 8.0f, 8.0f), m_brush.Get());
        m_brush->SetColor(rgba(0xFFFFFF, 1.0f));
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(wx, wy), 8.0f, 8.0f), m_brush.Get(), 2.0f);
    }

    // 6. Live Player Position & Heading
    if (tel.valid) {
        double ptx = 0, pty = 0;
        st.cfg.cal.worldToTile01(tel.wx, tel.wy, ptx, pty);
        float px = 0, py = 0;
        st.tile01ToScreen(ptx, pty, px, py);
        renderPlayerArrow(dc, px, py, gtaHeadingToScreenCwRad(tel.pedHeadingRad), 11.5f);
    }

    // 7. Gamepad center crosshair reticle (shown when using controller on map canvas)
    if (st.usingGamepad && st.focus == UiFocus::MapCanvas) {
        float cx = (st.mapRect.left + st.mapRect.right) * 0.5f;
        float cy = (st.mapRect.top + st.mapRect.bottom) * 0.5f;
        uint32_t retCol = st.hoveredMarker.valid() ? 0xFF4DA6 : 0x38E8FF;
        m_brush->SetColor(rgba(retCol, 0.90f));
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 12.0f, 12.0f), m_brush.Get(), 1.6f);
        dc->DrawLine(D2D1::Point2F(cx - 18.0f, cy), D2D1::Point2F(cx - 6.0f, cy), m_brush.Get(), 1.6f);
        dc->DrawLine(D2D1::Point2F(cx + 6.0f, cy), D2D1::Point2F(cx + 18.0f, cy), m_brush.Get(), 1.6f);
        dc->DrawLine(D2D1::Point2F(cx, cy - 18.0f), D2D1::Point2F(cx, cy - 6.0f), m_brush.Get(), 1.6f);
        dc->DrawLine(D2D1::Point2F(cx, cy + 6.0f), D2D1::Point2F(cx, cy + 18.0f), m_brush.Get(), 1.6f);
    }

    // 8. Live cursor / crosshair world coordinates badge at bottom-left of map canvas
    {
        float refX = st.usingGamepad ? ((st.mapRect.left + st.mapRect.right) * 0.5f) : st.mouseX;
        float refY = st.usingGamepad ? ((st.mapRect.top + st.mapRect.bottom) * 0.5f) : st.mouseY;
        double ctx = st.camTx, cty = st.camTy;
        if (ptIn(st.mapRect, refX, refY)) st.screenToTile01(refX, refY, ctx, cty);
        double cwx = 0, cwy = 0;
        st.cfg.cal.tile01ToWorld(ctx, cty, cwx, cwy);

        wchar_t coordBuf[128];
        if (isEn(st)) {
            if (tel.valid) {
                std::swprintf(coordBuf, 128, L"Cursor: %.0f, %.0f  |  Player: %.0f, %.0f  |  Zoom %.1fx",
                              cwx, cwy, tel.wx, tel.wy, st.zoom);
            } else {
                std::swprintf(coordBuf, 128, L"Cursor: %.0f, %.0f  |  Zoom %.1fx", cwx, cwy, st.zoom);
            }
        } else {
            if (tel.valid) {
                std::swprintf(coordBuf, 128, L"光标: %.0f, %.0f  |  玩家: %.0f, %.0f  |  缩放 %.1fx",
                              cwx, cwy, tel.wx, tel.wy, st.zoom);
            } else {
                std::swprintf(coordBuf, 128, L"光标: %.0f, %.0f  |  缩放 %.1fx", cwx, cwy, st.zoom);
            }
        }
        D2D1_RECT_F br = D2D1::RectF(st.mapRect.left + 12.0f, st.mapRect.bottom - 32.0f,
                                     st.mapRect.left + 370.0f, st.mapRect.bottom - 8.0f);
        m_brush->SetColor(rgba(0x0B0F18, 0.86f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(br, 6.0f, 6.0f), m_brush.Get());
        m_brush->SetColor(rgba(0x9BB4D4, 0.95f));
        dc->DrawText(coordBuf, static_cast<UINT32>(std::wcslen(coordBuf)), m_fontSmall.Get(),
                     D2D1::RectF(br.left + 10.0f, br.top, br.right - 8.0f, br.bottom), m_brush.Get());
    }
}

void UiRenderer::renderTopBar(ID2D1DeviceContext* dc, OverlayAppState& st) {
    m_brush->SetColor(rgba(0x0E1320, 0.98f));
    dc->FillRectangle(st.topBarRect, m_brush.Get());
    m_brush->SetColor(rgba(0x24314A, 1.0f));
    dc->DrawLine(D2D1::Point2F(st.topBarRect.left, st.topBarRect.bottom),
                 D2D1::Point2F(st.topBarRect.right, st.topBarRect.bottom), m_brush.Get(), 1.0f);

    float y0 = st.topBarRect.top + 9.0f;
    float y1 = st.topBarRect.bottom - 9.0f;
    float x = st.topBarRect.left + 12.0f;

    // Sidebar collapse button
    D2D1_RECT_F sbBtn = D2D1::RectF(x, y0, x + 32.0f, y1);
    drawPillButton(dc, st, BTN_SIDEBAR_TOGGLE, sbBtn, st.sidebarCollapsed ? L"»" : L"«",
                   false, ptIn(sbBtn, st.mouseX, st.mouseY));
    x += 40.0f;

    // Title
    m_brush->SetColor(rgba(0x38E8FF, 1.0f));
    dc->DrawText(L"LEONIDA MAP", 11, m_fontTitle.Get(), D2D1::RectF(x, st.topBarRect.top, x + 135.0f, st.topBarRect.bottom), m_brush.Get());
    x += 136.0f;

    // Source selector pills
    auto addBtn = [&](int id, float w, const std::wstring& lbl, bool active, uint32_t acc = 0x38E8FF) {
        D2D1_RECT_F r = D2D1::RectF(x, y0, x + w, y1);
        drawPillButton(dc, st, id, r, lbl, active, ptIn(r, st.mouseX, st.mouseY), acc);
        x += w + 6.0f;
    };

    addBtn(BTN_SRC_GAMERSKY, 90.0f, tr(st, L"Gamersky ZH", L"游民星空 中文"), st.cfg.source == MapSource::Gamersky, 0xFF4DA6);
    addBtn(BTN_SRC_MAPGENIE, 92.0f, L"MapGenie EN", st.cfg.source == MapSource::MapGenie, 0x38E8FF);
    addBtn(BTN_SRC_BOTH,     68.0f, tr(st, L"Merged", L"双源合并"), st.cfg.source == MapSource::Both, 0xC070FF);
    x += 6.0f;

    addBtn(BTN_THEME_TOGGLE,   64.0f, st.cfg.theme == MapTheme::Day ? tr(st, L"☀ Day", L"☀ 日间") : tr(st, L"🌙 Night", L"🌙 夜间"), true, 0xFFAA3B);
    addBtn(BTN_MINIMAP_TOGGLE, 74.0f, st.cfg.minimapEnabled ? tr(st, L"Mini:ON", L"小地图:开") : tr(st, L"Mini:OFF", L"小地图:关"), st.cfg.minimapEnabled, 0x38D9A9);
    addBtn(BTN_MINIMAP_ROTATE, 74.0f, st.cfg.minimapRotate ? tr(st, L"Rot:Head", L"雷达:旋转") : tr(st, L"Rot:North", L"雷达:北上"), st.cfg.minimapRotate, 0x38D9A9);
    addBtn(BTN_FREEZE_TOGGLE,  76.0f, st.cfg.freezeOnBigMap ? tr(st, L"Freeze:ON", L"冻结角色:开") : tr(st, L"Freeze:OFF", L"冻结角色:关"), st.cfg.freezeOnBigMap, 0x74C0FC);
    addBtn(BTN_HD_TILES_TOGGLE,66.0f, st.cfg.onlineHdTiles ? tr(st, L"HD Tiles", L"在线高清") : tr(st, L"Offline", L"纯离线"), st.cfg.onlineHdTiles, 0x69DB7C);
    addBtn(BTN_RECENTER,       74.0f, tr(st, L"◎ Player", L"◎ 定位玩家"), false, 0x38E8FF);

    // Right side: Language pill + Progress badge + Close button
    float rx = st.topBarRect.right - 12.0f;
    D2D1_RECT_F closeR = D2D1::RectF(rx - 62.0f, y0, rx, y1);
    drawPillButton(dc, st, BTN_CLOSE, closeR, tr(st, L"✕ Close", L"✕ 关闭"), false, ptIn(closeR, st.mouseX, st.mouseY), 0xFF5E7E);
    rx -= 68.0f;

    D2D1_RECT_F langR = D2D1::RectF(rx - 44.0f, y0, rx, y1);
    drawPillButton(dc, st, BTN_LANG_TOGGLE, langR, isEn(st) ? L"EN" : L"中文", true, ptIn(langR, st.mouseX, st.mouseY), 0x38E8FF);
    rx -= 52.0f;

    int coll = 0, total = 0;
    st.data.totalsFor(st.cfg.source, coll, total);
    wchar_t progBuf[64];
    std::swprintf(progBuf, 64, isEn(st) ? L"Found %d / %d" : L"已收集 %d / %d", coll, total);
    D2D1_RECT_F progR = D2D1::RectF(rx - 134.0f, y0, rx, y1);
    m_brush->SetColor(rgba(0x162033, 0.92f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(progR, 6.0f, 6.0f), m_brush.Get());
    m_brush->SetColor(rgba(0x38D9A9, 1.0f));
    dc->DrawText(progBuf, static_cast<UINT32>(std::wcslen(progBuf)), m_fontSmallCenter.Get(), progR, m_brush.Get());
}

void UiRenderer::renderSidebar(ID2D1DeviceContext* dc, OverlayAppState& st, TileManager& tiles,
                               const PlayerTelemetry& tel) {
    m_brush->SetColor(rgba(0x0D121E, 0.96f));
    dc->FillRectangle(st.sidebarRect, m_brush.Get());
    m_brush->SetColor(rgba(0x24314A, 1.0f));
    dc->DrawLine(D2D1::Point2F(st.sidebarRect.right, st.sidebarRect.top),
                 D2D1::Point2F(st.sidebarRect.right, st.sidebarRect.bottom), m_brush.Get(), 1.0f);

    if (st.usingGamepad && st.focus == UiFocus::Sidebar) {
        m_brush->SetColor(rgba(0xFF4DA6, 0.70f));
        dc->DrawRectangle(st.sidebarRect, m_brush.Get(), 2.0f);
    }

    float x0 = st.sidebarRect.left + 10.0f;
    float x1 = st.sidebarRect.right - 10.0f;
    float y = st.sidebarRect.top + 10.0f;

    // Search box
    D2D1_RECT_F searchR = D2D1::RectF(x0, y, x1 - (st.searchW.empty() ? 0.0f : 28.0f), y + 32.0f);
    st.buttons.push_back({BTN_SEARCH_BOX, searchR});
    m_brush->SetColor(rgba(0x161E2F, 0.96f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(searchR, 6.0f, 6.0f), m_brush.Get());
    m_brush->SetColor(st.searchFocused ? rgba(0x38E8FF, 1.0f) : rgba(0x2F3F5E, 1.0f));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(searchR, 6.0f, 6.0f), m_brush.Get(), st.searchFocused ? 1.5f : 1.0f);

    std::wstring disp = st.searchW.empty()
        ? (st.searchFocused ? L"|" : tr(st, L"🔍 Search markers / categories (/)...", L"🔍 搜索点位/分类/攻略 (按 / 键)..."))
        : (st.searchFocused ? (st.searchW + L"|") : st.searchW);
    m_brush->SetColor(st.searchW.empty() ? rgba(0x7084A6, 0.95f) : rgba(0xFFFFFF, 1.0f));
    dc->DrawText(disp.c_str(), static_cast<UINT32>(disp.size()), m_fontBody.Get(),
                 D2D1::RectF(searchR.left + 10.0f, searchR.top, searchR.right - 8.0f, searchR.bottom), m_brush.Get());

    if (!st.searchW.empty()) {
        D2D1_RECT_F clrR = D2D1::RectF(x1 - 24.0f, y + 2.0f, x1, y + 30.0f);
        drawPillButton(dc, st, BTN_SEARCH_CLEAR, clrR, L"✕", false, ptIn(clrR, st.mouseX, st.mouseY), 0xFF5E7E);
    }
    y += 40.0f;

    // Quick Filter Presets Row
    float bw = (x1 - x0 - 12.0f) / 4.0f;
    auto pbtn = [&](int idx, int id, const std::wstring& lbl, bool active, uint32_t acc = 0x38E8FF) {
        float bx = x0 + idx * (bw + 4.0f);
        D2D1_RECT_F r = D2D1::RectF(bx, y, bx + bw, y + 26.0f);
        drawPillButton(dc, st, id, r, lbl, active, ptIn(r, st.mouseX, st.mouseY), acc);
    };
    pbtn(0, BTN_PRESET_CORE,    tr(st, L"Core",   L"核心收集"), false, 0xFF4DA6);
    pbtn(1, BTN_PRESET_ALL,     tr(st, L"All",    L"全选"),     false, 0x38D9A9);
    pbtn(2, BTN_PRESET_NONE,    tr(st, L"None",   L"清空"),     false, 0xFF6B6B);
    pbtn(3, BTN_HIDE_COLLECTED, tr(st, L"Unseen", L"隐已收集"), st.cfg.hideCollected, 0xFFAA3B);
    y += 34.0f;

    // Rebuild list rows
    st.rebuildSidebarRows(tel);
    st.sidebarListRect = D2D1::RectF(st.sidebarRect.left + 4.0f, y, st.sidebarRect.right - 4.0f, st.sidebarRect.bottom - 6.0f);

    float listH = std::max(1.0f, st.sidebarListRect.bottom - st.sidebarListRect.top);
    float totalH = static_cast<float>(st.sidebarRows.size()) * kSidebarRowH;
    st.sidebarMaxScroll = std::max(0.0f, totalH - listH);
    st.sidebarScroll = std::clamp(st.sidebarScroll, 0.0f, st.sidebarMaxScroll);

    dc->PushAxisAlignedClip(st.sidebarListRect, D2D1_ANTIALIAS_MODE_ALIASED);

    int firstRow = std::max(0, static_cast<int>(st.sidebarScroll / kSidebarRowH));
    int lastRow  = std::min(static_cast<int>(st.sidebarRows.size()) - 1,
                            static_cast<int>((st.sidebarScroll + listH) / kSidebarRowH) + 1);

    for (int i = firstRow; i <= lastRow; ++i) {
        const auto& row = st.sidebarRows[i];
        float ry0 = st.sidebarListRect.top + i * kSidebarRowH - st.sidebarScroll;
        D2D1_RECT_F rr = D2D1::RectF(st.sidebarListRect.left + 4.0f, ry0 + 1.0f,
                                     st.sidebarListRect.right - 8.0f, ry0 + kSidebarRowH - 2.0f);

        bool hovered = ptIn(rr, st.mouseX, st.mouseY) && ptIn(st.sidebarListRect, st.mouseX, st.mouseY);
        bool padCur  = (st.focus == UiFocus::Sidebar && i == st.sidebarCursor);

        if (padCur) {
            m_brush->SetColor(rgba(0xFF4DA6, 0.28f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(rr, 5.0f, 5.0f), m_brush.Get());
            m_brush->SetColor(rgba(0xFF4DA6, 0.90f));
            dc->DrawRoundedRectangle(D2D1::RoundedRect(rr, 5.0f, 5.0f), m_brush.Get(), 1.2f);
        } else if (hovered) {
            m_brush->SetColor(rgba(0x1D283E, 0.92f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(rr, 5.0f, 5.0f), m_brush.Get());
        } else if (row.kind == SidebarRow::Kind::Group) {
            m_brush->SetColor(rgba(0x131B2B, 0.85f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(rr, 5.0f, 5.0f), m_brush.Get());
        }

        const auto& ds = st.data.datasetFor(row.source);
        if (row.kind == SidebarRow::Kind::Group) {
            const auto& g = ds.groups[row.groupIdx];
            int enabledCats = 0;
            for (int ci : g.categoryIndices) if (ds.categories[ci].enabled) ++enabledCats;

            // Color bar
            m_brush->SetColor(rgba(g.rgb, 0.95f));
            dc->FillRectangle(D2D1::RectF(rr.left + 3.0f, rr.top + 5.0f, rr.left + 6.0f, rr.bottom - 5.0f), m_brush.Get());

            std::wstring label = (g.expanded ? L"▾ " : L"▸ ") + g.wname;
            if (st.cfg.source == MapSource::Both) {
                label += (row.source == MapSource::Gamersky) ? tr(st, L" [GS]", L" [游民]") : L" [MG]";
            }
            m_brush->SetColor(rgba(0xECF4FF, 1.0f));
            dc->DrawText(label.c_str(), static_cast<UINT32>(label.size()), m_fontBody.Get(),
                         D2D1::RectF(rr.left + 12.0f, rr.top, rr.right - 68.0f, rr.bottom), m_brush.Get());

            // Group enabled badge / toggle chip on right
            wchar_t cnt[32];
            std::swprintf(cnt, 32, L"%d/%zu", enabledCats, g.categoryIndices.size());
            D2D1_RECT_F badgeR = D2D1::RectF(rr.right - 56.0f, rr.top + 4.0f, rr.right - 6.0f, rr.bottom - 4.0f);
            m_brush->SetColor(enabledCats > 0 ? rgba(0x38E8FF, 0.25f) : rgba(0x1A2233, 0.9f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(badgeR, 4.0f, 4.0f), m_brush.Get());
            m_brush->SetColor(enabledCats > 0 ? rgba(0x38E8FF, 1.0f) : rgba(0x6E80A0, 1.0f));
            dc->DrawText(cnt, static_cast<UINT32>(std::wcslen(cnt)), m_fontSmallCenter.Get(), badgeR, m_brush.Get());
        } else if (row.kind == SidebarRow::Kind::Category) {
            const auto& c = ds.categories[row.catIdx];
            // Checkbox indicator
            D2D1_RECT_F cb = D2D1::RectF(rr.left + 16.0f, rr.top + 7.0f, rr.left + 29.0f, rr.top + 20.0f);
            if (c.enabled) {
                m_brush->SetColor(rgba(c.rgb, 0.95f));
                dc->FillRoundedRectangle(D2D1::RoundedRect(cb, 3.0f, 3.0f), m_brush.Get());
                m_brush->SetColor(rgba(0x090D16, 1.0f));
                dc->DrawLine(D2D1::Point2F(cb.left + 2.5f, cb.top + 6.5f), D2D1::Point2F(cb.left + 5.2f, cb.top + 9.5f), m_brush.Get(), 1.8f);
                dc->DrawLine(D2D1::Point2F(cb.left + 5.2f, cb.top + 9.5f), D2D1::Point2F(cb.left + 10.2f, cb.top + 3.2f), m_brush.Get(), 1.8f);
            } else {
                m_brush->SetColor(rgba(0x475A7B, 0.90f));
                dc->DrawRoundedRectangle(D2D1::RoundedRect(cb, 3.0f, 3.0f), m_brush.Get(), 1.2f);
            }

            // Tiny category icon
            renderMarkerIcon(dc, tiles, row.source, &c, rr.left + 44.0f, (rr.top + rr.bottom) * 0.5f,
                             8.0f, false, false, c.enabled ? 1.0f : 0.45f);

            m_brush->SetColor(c.enabled ? rgba(0xE8F1FF, 1.0f) : rgba(0x7C8CA8, 0.92f));
            dc->DrawText(c.wname.c_str(), static_cast<UINT32>(c.wname.size()), m_fontSmall.Get(),
                         D2D1::RectF(rr.left + 58.0f, rr.top, rr.right - 58.0f, rr.bottom), m_brush.Get());

            wchar_t cnt[32];
            if (c.collectedCount > 0) std::swprintf(cnt, 32, L"%d/%d", c.collectedCount, c.totalCount);
            else std::swprintf(cnt, 32, L"%d", c.totalCount);
            m_brush->SetColor(c.collectedCount == c.totalCount && c.totalCount > 0 ? rgba(0x38D9A9, 1.0f) : rgba(0x8CA0C2, 0.92f));
            dc->DrawText(cnt, static_cast<UINT32>(std::wcslen(cnt)), m_fontSmallCenter.Get(),
                         D2D1::RectF(rr.right - 56.0f, rr.top, rr.right - 4.0f, rr.bottom), m_brush.Get());
        } else if (row.kind == SidebarRow::Kind::SearchResult) {
            if (const Marker* m = st.data.getMarker(row.markerRef)) {
                const Category* cat = st.data.getCategory(row.markerRef);
                bool coll = st.data.progress.isCollected(m->progressKey);
                renderMarkerIcon(dc, tiles, row.source, cat, rr.left + 18.0f, (rr.top + rr.bottom) * 0.5f,
                                 8.0f, coll, false);
                m_brush->SetColor(coll ? rgba(0x7D92A8, 0.85f) : rgba(0xFFFFFF, 1.0f));
                dc->DrawText(m->wtitle.c_str(), static_cast<UINT32>(m->wtitle.size()), m_fontSmall.Get(),
                             D2D1::RectF(rr.left + 32.0f, rr.top, rr.right - 56.0f, rr.bottom), m_brush.Get());
                if (tel.valid) {
                    double wx = 0, wy = 0;
                    st.cfg.cal.tile01ToWorld(m->tx, m->ty, wx, wy);
                    std::wstring dstr = formatDist(distanceMeters(tel.wx, tel.wy, wx, wy));
                    m_brush->SetColor(rgba(0x38E8FF, 0.90f));
                    dc->DrawText(dstr.c_str(), static_cast<UINT32>(dstr.size()), m_fontSmallCenter.Get(),
                                 D2D1::RectF(rr.right - 56.0f, rr.top, rr.right - 4.0f, rr.bottom), m_brush.Get());
                }
            }
        }
    }

    // Subtle scrollbar thumb
    if (st.sidebarMaxScroll > 1.0f) {
        float ratio = listH / totalH;
        float thumbH = std::max(28.0f, listH * ratio);
        float thumbY = st.sidebarListRect.top + (st.sidebarScroll / st.sidebarMaxScroll) * (listH - thumbH);
        m_brush->SetColor(rgba(0x38E8FF, 0.45f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(st.sidebarListRect.right - 5.0f, thumbY, st.sidebarListRect.right - 1.0f, thumbY + thumbH),
            2.0f, 2.0f), m_brush.Get());
    }

    dc->PopAxisAlignedClip();
}

void UiRenderer::renderDetailCard(ID2D1DeviceContext* dc, OverlayAppState& st, TileManager& tiles,
                                  const PlayerTelemetry& tel) {
    const Marker* m = st.data.getMarker(st.selectedMarker);
    if (!m) return;
    const Category* cat = st.data.getCategory(st.selectedMarker);
    bool coll = st.data.progress.isCollected(m->progressKey);

    float cardW = std::clamp(st.viewW * 0.22f, 310.0f, 390.0f);
    float cardH = std::clamp(st.mapRect.bottom - st.mapRect.top - 32.0f, 260.0f, 480.0f);
    st.detailRect = D2D1::RectF(st.mapRect.right - cardW - 14.0f, st.mapRect.top + 14.0f,
                                st.mapRect.right - 14.0f, st.mapRect.top + 14.0f + cardH);

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(st.detailRect, 10.0f, 10.0f);
    m_brush->SetColor(rgba(0x0D1320, 0.96f));
    dc->FillRoundedRectangle(rr, m_brush.Get());
    m_brush->SetColor(rgba(cat ? cat->rgb : 0x38E8FF, 0.85f));
    dc->DrawRoundedRectangle(rr, m_brush.Get(), 1.5f);

    float x0 = st.detailRect.left + 14.0f;
    float x1 = st.detailRect.right - 14.0f;
    float y = st.detailRect.top + 14.0f;

    // Header: Icon + Source/Category + Close button
    renderMarkerIcon(dc, tiles, st.selectedMarker.source, cat, x0 + 14.0f, y + 16.0f, 13.0f, coll, false);

    std::wstring srcTag = (st.selectedMarker.source == MapSource::Gamersky) ? tr(st, L"Gamersky", L"游民星空") : L"MapGenie";
    std::wstring catLine = srcTag + (cat ? (L"  ·  " + cat->wname) : L"");
    m_brush->SetColor(rgba(cat ? cat->rgb : 0x38E8FF, 1.0f));
    dc->DrawText(catLine.c_str(), static_cast<UINT32>(catLine.size()), m_fontSmall.Get(),
                 D2D1::RectF(x0 + 36.0f, y, x1 - 30.0f, y + 16.0f), m_brush.Get());

    D2D1_RECT_F closeR = D2D1::RectF(x1 - 24.0f, y - 2.0f, x1, y + 22.0f);
    drawPillButton(dc, st, BTN_DETAIL_CLOSE, closeR, L"✕", false, ptIn(closeR, st.mouseX, st.mouseY), 0xFF5E7E);

    // Marker Title
    m_brush->SetColor(rgba(0xFFFFFF, 1.0f));
    dc->DrawText(m->wtitle.c_str(), static_cast<UINT32>(m->wtitle.size()), m_fontTitle.Get(),
                 D2D1::RectF(x0 + 36.0f, y + 16.0f, x1 - 28.0f, y + 40.0f), m_brush.Get());
    y += 46.0f;

    // Coordinates & Distance strip
    double wx = 0, wy = 0;
    st.cfg.cal.tile01ToWorld(m->tx, m->ty, wx, wy);
    wchar_t meta[128];
    if (isEn(st)) {
        if (tel.valid) {
            std::swprintf(meta, 128, L"Coords: (%.1f, %.1f)  ·  Dist: %s",
                          wx, wy, formatDist(distanceMeters(tel.wx, tel.wy, wx, wy)).c_str());
        } else {
            std::swprintf(meta, 128, L"Coords: (%.1f, %.1f)", wx, wy);
        }
    } else {
        if (tel.valid) {
            std::swprintf(meta, 128, L"坐标: (%.1f, %.1f)   ·   距离: %s",
                          wx, wy, formatDist(distanceMeters(tel.wx, tel.wy, wx, wy)).c_str());
        } else {
            std::swprintf(meta, 128, L"坐标: (%.1f, %.1f)", wx, wy);
        }
    }
    m_brush->SetColor(rgba(0x95B2D6, 0.95f));
    dc->DrawText(meta, static_cast<UINT32>(std::wcslen(meta)), m_fontSmall.Get(),
                 D2D1::RectF(x0, y, x1, y + 20.0f), m_brush.Get());
    y += 24.0f;

    m_brush->SetColor(rgba(0x24314A, 1.0f));
    dc->DrawLine(D2D1::Point2F(x0, y), D2D1::Point2F(x1, y), m_brush.Get(), 1.0f);
    y += 8.0f;

    // Action buttons area reserved at bottom of card
    float actionsH = 74.0f;
    D2D1_RECT_F descClip = D2D1::RectF(x0, y, x1, st.detailRect.bottom - actionsH - 10.0f);
    dc->PushAxisAlignedClip(descClip, D2D1_ANTIALIAS_MODE_ALIASED);
    std::wstring body = m->wdesc.empty()
        ? tr(st, L"(No extra guide text for this marker. Click below to teleport or mark collected.)",
                 L"（该点位暂无补充文字攻略，可点击下方传送或标记已收集）")
        : m->wdesc;
    m_brush->SetColor(m->wdesc.empty() ? rgba(0x7083A3, 0.90f) : rgba(0xDDE8F8, 0.96f));
    D2D1_RECT_F descTextR = D2D1::RectF(descClip.left, descClip.top - st.detailScroll, descClip.right, descClip.top - st.detailScroll + 1200.0f);
    dc->DrawText(body.c_str(), static_cast<UINT32>(body.size()), m_fontDesc.Get(), descTextR, m_brush.Get());
    dc->PopAxisAlignedClip();

    // Primary Action Buttons
    float by1 = st.detailRect.bottom - actionsH;
    float halfW = (x1 - x0 - 8.0f) * 0.5f;
    D2D1_RECT_F collR = D2D1::RectF(x0, by1, x0 + halfW, by1 + 32.0f);
    D2D1_RECT_F tpR   = D2D1::RectF(x0 + halfW + 8.0f, by1, x1, by1 + 32.0f);

    drawPillButton(dc, st, BTN_DETAIL_COLLECT, collR,
                   coll ? tr(st, L"✓ Collected (A/C)", L"✓ 已收集 (A/C 取消)")
                        : tr(st, L"○ Mark Collected (A/C)", L"○ 标记已收集 (A/C)"),
                   coll, ptIn(collR, st.mouseX, st.mouseY), 0x38D9A9);
    drawPillButton(dc, st, BTN_DETAIL_TELEPORT, tpR,
                   tr(st, L"⚡ Teleport Here (X/G)", L"⚡ 传送到此处 (X/G)"),
                   true, ptIn(tpR, st.mouseX, st.mouseY), 0xFF4DA6);

    // Secondary Calibration Buttons
    float by2 = by1 + 38.0f;
    D2D1_RECT_F calR = D2D1::RectF(x0, by2, x1 - 78.0f, by2 + 26.0f);
    D2D1_RECT_F rstR = D2D1::RectF(x1 - 72.0f, by2, x1, by2 + 26.0f);
    drawPillButton(dc, st, BTN_DETAIL_CALIBRATE, calR,
                   tr(st, L"⊕ Calibrate player pos to this marker", L"⊕ 校准玩家位置对齐到此点"),
                   false, ptIn(calR, st.mouseX, st.mouseY), 0xFFAA3B);
    drawPillButton(dc, st, BTN_DETAIL_CAL_RESET, rstR, tr(st, L"Reset", L"重置校准"), false,
                   ptIn(rstR, st.mouseX, st.mouseY), 0x74C0FC);
}

void UiRenderer::renderBottomBar(ID2D1DeviceContext* dc, OverlayAppState& st) {
    m_brush->SetColor(rgba(0x0E1320, 0.98f));
    dc->FillRectangle(st.bottomBarRect, m_brush.Get());
    m_brush->SetColor(rgba(0x24314A, 1.0f));
    dc->DrawLine(D2D1::Point2F(st.bottomBarRect.left, st.bottomBarRect.top),
                 D2D1::Point2F(st.bottomBarRect.right, st.bottomBarRect.top), m_brush.Get(), 1.0f);

    std::wstring hints;
    if (st.usingGamepad) {
        if (st.focus == UiFocus::Sidebar) {
            hints = tr(st,
                L"[Pad·Sidebar]  D-Pad Up/Down: Move   Left/Right: Expand/Collapse   A: Toggle/Jump   LB: Map   RB: Source   R3: Day/Night   L3: Hide Found   B: Back",
                L"[手柄·侧栏]  十字键上下: 选择   左右: 展开/折叠   A: 开关分类/跳转   LB: 切回地图   RB: 切数据源   R3: 日/夜   L3: 隐已收集   B: 返回");
        } else {
            hints = tr(st,
                L"[Pad·Map]  L-Stick: Pan   LT/RT: Zoom   D-Pad: Snap Marker   A: Select/Collect   X: Teleport   Y: Player   LB: Sidebar   RB: Source   B: Close",
                L"[手柄·地图]  左摇杆: 平移   LT/RT: 缩放   十字键: 吸附最近点位   A: 选中/标记收集   X: 传送   Y: 定位玩家   LB: 切换侧栏   RB: 切数据源   B: 关闭");
        }
    } else {
        hints = tr(st,
            L"[KB/M]  Drag: Pan   Wheel: Zoom   LClick: Details   DblClick: Collect   RClick: Teleport   /: Search   Tab: Source   T: Day/Night   Space: Player   Esc/N: Close  |  Pad: LB+↓",
            L"[键鼠]  左键拖拽: 平移   滚轮: 缩放   左键点位: 详情   双击: 标记收集   右键: 快速传送   /: 搜索   Tab: 切数据源   T: 日/夜   Space: 定位玩家   Esc/N: 关闭   |   手柄: LB+↓ 开关");
    }
    m_brush->SetColor(st.usingGamepad ? rgba(0x38E8FF, 0.95f) : rgba(0xA6BCD8, 0.95f));
    dc->DrawText(hints.c_str(), static_cast<UINT32>(hints.size()), m_fontSmall.Get(),
                 D2D1::RectF(st.bottomBarRect.left + 14.0f, st.bottomBarRect.top,
                             st.bottomBarRect.right - 14.0f, st.bottomBarRect.bottom),
                 m_brush.Get());
}

}  // namespace lmap
