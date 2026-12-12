#include "ui_renderer.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace lmap {

namespace {
constexpr float kRowH = 31.0f;

bool ptIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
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

inline bool isEn(const OverlayAppState& st) {
    return st.cfg.uiLanguage == UiLanguage::En;
}

inline const wchar_t* tr(const OverlayAppState& st, const wchar_t* en, const wchar_t* zh) {
    return isEn(st) ? en : zh;
}

const wchar_t* kQuickTagsZh[5] = {L"收藏卡", L"火烈鸟", L"改款武器", L"藏身处", L"出众载具"};
const wchar_t* kQuickTagsEn[5] = {L"Card", L"Mural", L"Stunt", L"Safehouse", L"ATM"};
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

    mkFont(15.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fontTitle);
    mkFont(13.0f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fontBody);
    mkFont(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fontBodyCenter);
    mkFont(11.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fontSmall);
    mkFont(11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fontSmallCenter);
    mkFont(12.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true, m_fontDesc);

    dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &m_brush);
    return (m_brush != nullptr);
}

void UiRenderer::shutdown() {
    m_brush.Reset();
    m_fontTitle.Reset();
    m_fontBody.Reset();
    m_fontBodyCenter.Reset();
    m_fontSmall.Reset();
    m_fontSmallCenter.Reset();
    m_fontDesc.Reset();
    m_dwrite.Reset();
    m_d2dFactory.Reset();
}

void UiRenderer::render(ID2D1DeviceContext* dc, OverlayAppState& st, IconAtlasManager& icons,
                        const PlayerTelemetry& tel, float viewW, float viewH) {
    st.viewW = viewW;
    st.viewH = viewH;
    st.buttons.clear();
    st.visiblePins.clear();

    dc->BeginDraw();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));

    if (!tel.screenFadedOut) {
        // 1. Direct projection overlay onto GTA VI's NATIVE world map!
        if (st.nativeMap.active) {
            if (st.cfg.overlayEnabled) {
                renderNativeMapPins(dc, st, icons, tel);
            }
            if (st.cfg.showMapBanner) {
                renderNativeMapBanner(dc, st);
            }
        } else if (!st.menuOpen && st.cfg.showNearbyHud && tel.valid) {
            renderNearbyHud(dc, st, icons, tel);
        }

        // 2. Floating Walkthrough Detail Card (shown when hovering a pin on native map OR pinning from menu)
        if ((st.nativeMap.active && st.cfg.overlayEnabled && st.activeDetailMarker().valid()) ||
            (st.menuOpen && st.activeDetailMarker().valid())) {
            renderDetailCard(dc, st, icons, tel);
        }

        // 3. Compact Left-Side Control Menu (leaving GTA VI's live native map visible beside it!)
        if (st.menuOpen) {
            renderControlMenu(dc, st, icons, tel);
        }

        // 4. Transient toast feedback
        if (st.toastTimer > 0.0 && !st.toastText.empty()) {
            renderToast(dc, st);
        }
    }

    dc->EndDraw();
}

void UiRenderer::renderMarkerIcon(ID2D1DeviceContext* dc, IconAtlasManager& icons, MapSource src,
                                  const Category* cat, float x, float y, float radius,
                                  bool collected, bool highlighted, float alpha) {
    float effAlpha = (collected ? 0.40f : 1.0f) * alpha;
    uint32_t col = cat ? cat->rgb : 0x38E8FF;

    if (highlighted) {
        m_brush->SetColor(rgba(0xFF4DA6, 0.34f * alpha));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius + 7.5f, radius + 7.5f), m_brush.Get());
        m_brush->SetColor(rgba(0x38E8FF, 0.96f * alpha));
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius + 4.2f, radius + 4.2f), m_brush.Get(), 2.2f);
    }

    ID2D1Bitmap* atlas = (src == MapSource::MapGenie) ? icons.mapgenieAtlas() : icons.gamerskyAtlas();
    if (atlas && cat && cat->iconRect.valid()) {
        m_brush->SetColor(rgba(0x0A0E17, 0.84f * effAlpha));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius + 1.6f, radius + 1.6f), m_brush.Get());
        m_brush->SetColor(rgba(col, 0.90f * effAlpha));
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius + 1.6f, radius + 1.6f), m_brush.Get(), 1.3f);

        D2D1_RECT_F srcR = D2D1::RectF(
            static_cast<float>(cat->iconRect.x),
            static_cast<float>(cat->iconRect.y),
            static_cast<float>(cat->iconRect.x + cat->iconRect.w),
            static_cast<float>(cat->iconRect.y + cat->iconRect.h)
        );
        float iconR = radius * 0.90f;
        D2D1_RECT_F dstR = D2D1::RectF(x - iconR, y - iconR, x + iconR, y + iconR);
        dc->DrawBitmap(atlas, dstR, effAlpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, srcR);
    } else {
        m_brush->SetColor(rgba(0x0A0E17, 0.88f * effAlpha));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius + 1.6f, radius + 1.6f), m_brush.Get());
        m_brush->SetColor(rgba(col, effAlpha));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius * 0.78f, radius * 0.78f), m_brush.Get());
    }

    if (collected) {
        float bx = x + radius * 0.72f;
        float by = y - radius * 0.72f;
        m_brush->SetColor(rgba(0x28D17C, 0.96f * alpha));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, by), 4.4f, 4.4f), m_brush.Get());
        m_brush->SetColor(rgba(0xFFFFFF, 0.96f * alpha));
        dc->DrawLine(D2D1::Point2F(bx - 2.0f, by), D2D1::Point2F(bx - 0.3f, by + 1.7f), m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(bx - 0.3f, by + 1.7f), D2D1::Point2F(bx + 2.3f, by - 1.7f), m_brush.Get(), 1.4f);
    }
}

void UiRenderer::renderNativeMapPins(ID2D1DeviceContext* dc, OverlayAppState& st, IconAtlasManager& icons,
                                     const PlayerTelemetry& /*tel*/) {
    // Estimate live zoom density in pixels per 100 world meters to auto-scale icon sizes gracefully
    float p0x = 0, p0y = 0, p1x = 0, p1y = 0;
    float pxPer100m = 18.0f;
    if (st.nativeMap.projectWorldToDip(st.nativeMap.camCenterX, st.nativeMap.camCenterY, st.viewW, st.viewH, p0x, p0y) &&
        st.nativeMap.projectWorldToDip(st.nativeMap.camCenterX + 100.0, st.nativeMap.camCenterY, st.viewW, st.viewH, p1x, p1y)) {
        pxPer100m = std::hypot(p1x - p0x, p1y - p0y);
    }

    float baseR = std::clamp(7.5f + std::log2(std::max(1.0f, pxPer100m)) * 1.15f, 7.5f, 13.5f) * st.cfg.iconScale;
    float alpha = st.cfg.overlayOpacity * (st.nativeMap.inInterior ? 0.35f : 1.0f);

    // Safe margin so icons don't overlap GTA VI's very top/bottom edge HUD bars unnecessarily
    const float margin = 24.0f;
    st.visiblePins.reserve(512);

    auto projectDataset = [&](const Dataset& ds) {
        if (!ds.loaded) return;
        for (int i = 0; i < static_cast<int>(ds.markers.size()); ++i) {
            const auto& m = ds.markers[i];
            if (m.catIndex >= 0 && !ds.categories[m.catIndex].enabled) continue;
            bool coll = st.data.progress.isCollected(m.progressKey);
            if (st.cfg.hideCollected && coll) continue;

            double wx = 0, wy = 0;
            st.markerWorldPos(m, wx, wy);
            float sx = 0, sy = 0;
            if (!st.nativeMap.projectWorldToDip(wx, wy, st.viewW, st.viewH, sx, sy)) continue;
            if (sx < -margin || sx > st.viewW + margin || sy < -margin || sy > st.viewH + margin) continue;

            MarkerRef ref{ds.source, i};
            st.visiblePins.push_back({ref, sx, sy, coll});

            if (ref == st.hoveredMarker || ref == st.pinnedMarker) continue;  // draw highlighted on top later
            const Category* cat = (m.catIndex >= 0) ? &ds.categories[m.catIndex] : nullptr;
            renderMarkerIcon(dc, icons, ds.source, cat, sx, sy, baseR, coll, false, alpha);
        }
    };

    if (st.cfg.source == MapSource::Gamersky || st.cfg.source == MapSource::Both) projectDataset(st.data.gamersky);
    if (st.cfg.source == MapSource::MapGenie || st.cfg.source == MapSource::Both) projectDataset(st.data.mapgenie);

    // Draw Hovered marker & tooltip on top
    if (st.hoveredMarker.valid() && st.hoveredMarker != st.pinnedMarker) {
        if (const Marker* m = st.data.getMarker(st.hoveredMarker)) {
            double wx = 0, wy = 0;
            st.markerWorldPos(*m, wx, wy);
            float sx = 0, sy = 0;
            if (st.nativeMap.projectWorldToDip(wx, wy, st.viewW, st.viewH, sx, sy)) {
                const Category* cat = st.data.getCategory(st.hoveredMarker);
                renderMarkerIcon(dc, icons, st.hoveredMarker.source, cat, sx, sy, baseR + 2.0f,
                                 st.data.progress.isCollected(m->progressKey), true, 1.0f);

                std::wstring tip = m->wtitle;
                if (cat && !cat->wname.empty()) tip = L"[" + cat->wname + L"] " + tip;
                float w = std::clamp(static_cast<float>(tip.size()) * 11.5f + 22.0f, 110.0f, 360.0f);
                D2D1_RECT_F tr = D2D1::RectF(sx - w * 0.5f, sy - baseR - 34.0f, sx + w * 0.5f, sy - baseR - 10.0f);
                m_brush->SetColor(rgba(0x0B101C, 0.94f));
                dc->FillRoundedRectangle(D2D1::RoundedRect(tr, 5.0f, 5.0f), m_brush.Get());
                m_brush->SetColor(rgba(0x38E8FF, 0.90f));
                dc->DrawRoundedRectangle(D2D1::RoundedRect(tr, 5.0f, 5.0f), m_brush.Get(), 1.1f);
                m_brush->SetColor(rgba(0xFFFFFF, 1.0f));
                dc->DrawText(tip.c_str(), static_cast<UINT32>(tip.size()), m_fontSmallCenter.Get(), tr, m_brush.Get());
            }
        }
    }

    // Draw Pinned / Searched marker with pulsing neon beacon (or edge pointer if currently off-screen!)
    if (st.pinnedMarker.valid()) {
        if (const Marker* m = st.data.getMarker(st.pinnedMarker)) {
            double wx = 0, wy = 0;
            st.markerWorldPos(*m, wx, wy);
            float sx = 0, sy = 0;
            if (st.nativeMap.projectWorldToDip(wx, wy, st.viewW, st.viewH, sx, sy)) {
                bool onScreen = (sx >= 16.0f && sx <= st.viewW - 16.0f && sy >= 16.0f && sy <= st.viewH - 16.0f);
                float pulse = 0.5f + 0.5f * static_cast<float>(std::sin(st.animTime * 5.0));
                if (onScreen) {
                    m_brush->SetColor(rgba(0xFF4DA6, 0.25f + 0.35f * pulse));
                    dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), baseR + 10.0f + pulse * 8.0f, baseR + 10.0f + pulse * 8.0f),
                                    m_brush.Get(), 2.2f);
                    const Category* cat = st.data.getCategory(st.pinnedMarker);
                    renderMarkerIcon(dc, icons, st.pinnedMarker.source, cat, sx, sy, baseR + 3.0f,
                                     st.data.progress.isCollected(m->progressKey), true, 1.0f);
                } else {
                    // Clamped directional edge indicator pointing toward off-screen pinned target
                    float ex = std::clamp(sx, 36.0f, st.viewW - 36.0f);
                    float ey = std::clamp(sy, 56.0f, st.viewH - 36.0f);
                    m_brush->SetColor(rgba(0xFF4DA6, 0.92f));
                    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ex, ey), 10.0f, 10.0f), m_brush.Get());
                    m_brush->SetColor(rgba(0xFFFFFF, 1.0f));
                    dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ex, ey), 10.0f + pulse * 4.0f, 10.0f + pulse * 4.0f), m_brush.Get(), 1.6f);
                }
            }
        }
    }
}

void UiRenderer::renderNativeMapBanner(ID2D1DeviceContext* dc, OverlayAppState& st) {
    int coll = 0, total = 0;
    st.data.totalsFor(st.cfg.source, coll, total);

    const wchar_t* srcLbl = (st.cfg.source == MapSource::MapGenie)
        ? L"MapGenie EN"
        : (st.cfg.source == MapSource::Both
            ? tr(st, L"Gamersky + MapGenie", L"游民+MapGenie 双源")
            : tr(st, L"Gamersky ZH", L"游民星空 中文"));

    wchar_t buf[256];
    if (isEn(st)) {
        std::swprintf(buf, 256,
                      L"LEONIDA OVERLAY  ·  %s  |  %s (%zu)  |  %d/%d  |  [%s] Menu  [%s] Toggle  [[/]] Sync(%dms)",
                      srcLbl, st.cfg.overlayEnabled ? L"ON" : L"HIDDEN", st.visiblePins.size(), coll, total,
                      MapDataStore::utf8ToWide(st.cfg.menuKeyName).c_str(),
                      MapDataStore::utf8ToWide(st.cfg.overlayToggleKeyName).c_str(),
                      st.cfg.syncDelayMs);
    } else {
        std::swprintf(buf, 256,
                      L"LEONIDA 覆盖层  ·  %s  |  %s (%zu点)  |  已收集 %d/%d  |  [%s] 菜单  [%s] 开关  [[/]] 同步(%dms)",
                      srcLbl, st.cfg.overlayEnabled ? L"叠加:开" : L"叠加:已隐藏", st.visiblePins.size(), coll, total,
                      MapDataStore::utf8ToWide(st.cfg.menuKeyName).c_str(),
                      MapDataStore::utf8ToWide(st.cfg.overlayToggleKeyName).c_str(),
                      st.cfg.syncDelayMs);
    }

    float w = std::min(st.viewW - 60.0f, 820.0f);
    float x = (st.viewW - w) * 0.5f;
    float y = 14.0f;
    D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + 30.0f);
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 15.0f, 15.0f);

    m_brush->SetColor(rgba(0x0A0F1A, 0.84f));
    dc->FillRoundedRectangle(rr, m_brush.Get());
    m_brush->SetColor(rgba(st.cfg.overlayEnabled ? 0x38E8FF : 0xFF6B6B, 0.72f));
    dc->DrawRoundedRectangle(rr, m_brush.Get(), 1.2f);
    m_brush->SetColor(rgba(0xE8F3FF, 0.96f));
    dc->DrawText(buf, static_cast<UINT32>(std::wcslen(buf)), m_fontSmallCenter.Get(), r, m_brush.Get());
}

void UiRenderer::drawPillButton(ID2D1DeviceContext* dc, OverlayAppState& st, int btnId,
                                const D2D1_RECT_F& r, const std::wstring& label,
                                bool active, bool hovered, uint32_t accentRgb) {
    if (st.menuOpen) st.buttons.push_back({btnId, r});
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 6.0f, 6.0f);
    if (active) {
        m_brush->SetColor(rgba(accentRgb, hovered ? 0.36f : 0.24f));
    } else {
        m_brush->SetColor(rgba(hovered ? 0x25324A : 0x161D2D, 0.92f));
    }
    dc->FillRoundedRectangle(rr, m_brush.Get());

    m_brush->SetColor(active ? rgba(accentRgb, 0.95f) : rgba(hovered ? 0x6E86B0 : 0x2B3850, 0.90f));
    dc->DrawRoundedRectangle(rr, m_brush.Get(), active ? 1.4f : 1.0f);

    m_brush->SetColor(active ? rgba(0xFFFFFF, 1.0f) : rgba(0xC8D6EA, 0.95f));
    dc->DrawText(label.c_str(), static_cast<UINT32>(label.size()), m_fontSmallCenter.Get(), r, m_brush.Get());
}

void UiRenderer::renderControlMenu(ID2D1DeviceContext* dc, OverlayAppState& st, IconAtlasManager& icons,
                                   const PlayerTelemetry& tel) {
    float op = st.cfg.menuOpacity;
    float panelW = std::clamp(st.viewW * 0.21f, 330.0f, 395.0f);
    float marginX = 20.0f;
    float marginY = 54.0f;
    st.menuRect = D2D1::RectF(marginX, marginY, marginX + panelW, st.viewH - 26.0f);

    D2D1_ROUNDED_RECT panelRR = D2D1::RoundedRect(st.menuRect, 12.0f, 12.0f);
    m_brush->SetColor(rgba(0x0B101C, 0.95f * op));
    dc->FillRoundedRectangle(panelRR, m_brush.Get());
    m_brush->SetColor(rgba(0x38E8FF, 0.78f));
    dc->DrawRoundedRectangle(panelRR, m_brush.Get(), 1.5f);

    float x0 = st.menuRect.left + 12.0f;
    float x1 = st.menuRect.right - 12.0f;
    float y = st.menuRect.top + 12.0f;

    // Header: Title + quick EN/中文 language toggle + Close button
    std::wstring titleStr = tr(st, L"LEONIDA OVERLAY", L"LEONIDA 地图覆盖层");
    m_brush->SetColor(rgba(0x38E8FF, 1.0f));
    dc->DrawText(titleStr.c_str(), static_cast<UINT32>(titleStr.size()), m_fontTitle.Get(),
                 D2D1::RectF(x0, y, x1 - 76.0f, y + 24.0f), m_brush.Get());

    D2D1_RECT_F langR = D2D1::RectF(x1 - 74.0f, y, x1 - 30.0f, y + 24.0f);
    drawPillButton(dc, st, BTN_LANG_TOGGLE, langR, isEn(st) ? L"EN" : L"中文", true,
                   ptIn(langR, st.mouseX, st.mouseY), 0x38E8FF);

    D2D1_RECT_F closeR = D2D1::RectF(x1 - 26.0f, y, x1, y + 24.0f);
    drawPillButton(dc, st, BTN_CLOSE_MENU, closeR, L"✕", false, ptIn(closeR, st.mouseX, st.mouseY), 0xFF5E7E);
    y += 26.0f;

    // Live sync status subline
    std::wstring syncText;
    if (isEn(st)) {
        syncText = st.nativeMap.active
            ? (L"● Synced to GTA VI Native Map  (" + std::to_wstring(st.visiblePins.size()) + L" pins visible)")
            : L"○ Open GTA VI world map (M / Pause Map) to project pins";
    } else {
        syncText = st.nativeMap.active
            ? (L"● 已同步游戏原生世界地图  (" + std::to_wstring(st.visiblePins.size()) + L" 点位显示中)")
            : L"○ 打开游戏原生地图 (M / 菜单地图) 即自动叠加点位";
    }
    m_brush->SetColor(st.nativeMap.active ? rgba(0x38D9A9, 0.96f) : rgba(0x9BB0CE, 0.90f));
    dc->DrawText(syncText.c_str(), static_cast<UINT32>(syncText.size()), m_fontSmall.Get(),
                 D2D1::RectF(x0, y, x1, y + 18.0f), m_brush.Get());
    y += 24.0f;

    // 3 Menu Tabs: Filters | Search | Settings
    float tabW = (x1 - x0 - 10.0f) / 3.0f;
    auto tabBtn = [&](int idx, int id, const std::wstring& lbl, MenuTab tab) {
        D2D1_RECT_F r = D2D1::RectF(x0 + idx * (tabW + 5.0f), y, x0 + idx * (tabW + 5.0f) + tabW, y + 28.0f);
        drawPillButton(dc, st, id, r, lbl, st.activeTab == tab, ptIn(r, st.mouseX, st.mouseY), 0xFF4DA6);
    };
    tabBtn(0, BTN_TAB_FILTERS,  tr(st, L"Filters",  L"分类筛选"), MenuTab::Filters);
    tabBtn(1, BTN_TAB_SEARCH,   tr(st, L"Search",   L"搜索点位"), MenuTab::Search);
    tabBtn(2, BTN_TAB_SETTINGS, tr(st, L"Settings", L"显示设置"), MenuTab::Settings);
    y += 36.0f;

    // Tab-specific top controls
    if (st.activeTab == MenuTab::Filters) {
        // Source selector row
        float sw = (x1 - x0 - 10.0f) / 3.0f;
        auto sbtn = [&](int idx, int id, const std::wstring& lbl, MapSource s, uint32_t acc) {
            D2D1_RECT_F r = D2D1::RectF(x0 + idx * (sw + 5.0f), y, x0 + idx * (sw + 5.0f) + sw, y + 26.0f);
            drawPillButton(dc, st, id, r, lbl, st.cfg.source == s, ptIn(r, st.mouseX, st.mouseY), acc);
        };
        sbtn(0, BTN_SRC_GAMERSKY, tr(st, L"Gamersky", L"游民 中文"), MapSource::Gamersky, 0xFF4DA6);
        sbtn(1, BTN_SRC_MAPGENIE, L"MapGenie",                        MapSource::MapGenie, 0x38E8FF);
        sbtn(2, BTN_SRC_BOTH,     tr(st, L"Merged",   L"双源合并"),  MapSource::Both,     0xC070FF);
        y += 32.0f;

        // Preset buttons row
        float pw = (x1 - x0 - 12.0f) / 4.0f;
        auto pbtn = [&](int idx, int id, const std::wstring& lbl, bool act, uint32_t acc) {
            D2D1_RECT_F r = D2D1::RectF(x0 + idx * (pw + 4.0f), y, x0 + idx * (pw + 4.0f) + pw, y + 25.0f);
            drawPillButton(dc, st, id, r, lbl, act, ptIn(r, st.mouseX, st.mouseY), acc);
        };
        pbtn(0, BTN_PRESET_CORE,    tr(st, L"Core",   L"核心收集"), false, 0xFF4DA6);
        pbtn(1, BTN_PRESET_ALL,     tr(st, L"All",    L"全选"),     false, 0x38D9A9);
        pbtn(2, BTN_PRESET_NONE,    tr(st, L"None",   L"清空"),     false, 0xFF6B6B);
        pbtn(3, BTN_HIDE_COLLECTED, tr(st, L"Unseen", L"隐已收集"), st.cfg.hideCollected, 0xFFAA3B);
        y += 32.0f;
    } else if (st.activeTab == MenuTab::Search) {
        // Search box
        D2D1_RECT_F sr = D2D1::RectF(x0, y, x1 - (st.searchW.empty() ? 0.0f : 28.0f), y + 30.0f);
        st.buttons.push_back({BTN_SEARCH_BOX, sr});
        m_brush->SetColor(rgba(0x161E2F, 0.96f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(sr, 6.0f, 6.0f), m_brush.Get());
        m_brush->SetColor(st.searchFocused ? rgba(0x38E8FF, 1.0f) : rgba(0x2F3F5E, 1.0f));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(sr, 6.0f, 6.0f), m_brush.Get(), st.searchFocused ? 1.5f : 1.0f);

        std::wstring disp = st.searchW.empty()
            ? (st.searchFocused ? L"|" : tr(st, L"🔍 Search markers / categories (/ or click)", L"🔍 输入点位/分类/攻略 (点击或按 / )"))
            : (st.searchFocused ? (st.searchW + L"|") : st.searchW);
        m_brush->SetColor(st.searchW.empty() ? rgba(0x7084A6, 0.95f) : rgba(0xFFFFFF, 1.0f));
        dc->DrawText(disp.c_str(), static_cast<UINT32>(disp.size()), m_fontBody.Get(),
                     D2D1::RectF(sr.left + 9.0f, sr.top, sr.right - 8.0f, sr.bottom), m_brush.Get());
        if (!st.searchW.empty()) {
            D2D1_RECT_F clr = D2D1::RectF(x1 - 24.0f, y + 2.0f, x1, y + 28.0f);
            drawPillButton(dc, st, BTN_SEARCH_CLEAR, clr, L"✕", false, ptIn(clr, st.mouseX, st.mouseY), 0xFF5E7E);
        }
        y += 36.0f;

        // Quick tags row
        float tw = (x1 - x0 - 16.0f) / 5.0f;
        bool useEnTags = (st.cfg.source == MapSource::MapGenie) || (st.cfg.source == MapSource::Both && isEn(st));
        const wchar_t** tags = useEnTags ? kQuickTagsEn : kQuickTagsZh;
        for (int i = 0; i < 5; ++i) {
            D2D1_RECT_F r = D2D1::RectF(x0 + i * (tw + 4.0f), y, x0 + i * (tw + 4.0f) + tw, y + 24.0f);
            drawPillButton(dc, st, BTN_QUICK_TAG_0 + i, r, tags[i], st.searchW == tags[i],
                           ptIn(r, st.mouseX, st.mouseY), 0x38E8FF);
        }
        y += 30.0f;
    }

    // Bottom footer hints inside menu panel
    float footerH = 44.0f;
    D2D1_RECT_F footR = D2D1::RectF(st.menuRect.left + 10.0f, st.menuRect.bottom - footerH,
                                    st.menuRect.right - 10.0f, st.menuRect.bottom - 6.0f);

    // Scrollable main list region
    st.rebuildMenuRows(tel);
    st.listRect = D2D1::RectF(st.menuRect.left + 6.0f, y, st.menuRect.right - 6.0f, footR.top - 6.0f);
    float listH = std::max(1.0f, st.listRect.bottom - st.listRect.top);
    float totalH = static_cast<float>(st.menuRows.size()) * kRowH;
    st.listMaxScroll = std::max(0.0f, totalH - listH);
    st.listScroll = std::clamp(st.listScroll, 0.0f, st.listMaxScroll);

    dc->PushAxisAlignedClip(st.listRect, D2D1_ANTIALIAS_MODE_ALIASED);

    int firstRow = std::max(0, static_cast<int>(st.listScroll / kRowH));
    int lastRow  = std::min(static_cast<int>(st.menuRows.size()) - 1,
                            static_cast<int>((st.listScroll + listH) / kRowH) + 1);

    for (int i = firstRow; i <= lastRow; ++i) {
        const auto& row = st.menuRows[i];
        float ry0 = st.listRect.top + i * kRowH - st.listScroll;
        D2D1_RECT_F rr = D2D1::RectF(st.listRect.left + 4.0f, ry0 + 1.0f,
                                     st.listRect.right - 8.0f, ry0 + kRowH - 2.0f);

        bool hovered = ptIn(rr, st.mouseX, st.mouseY) && ptIn(st.listRect, st.mouseX, st.mouseY);

        if (hovered) {
            m_brush->SetColor(rgba(0x1C2840, 0.94f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(rr, 5.0f, 5.0f), m_brush.Get());
        } else if (row.kind == MenuListRow::Kind::Group || row.kind == MenuListRow::Kind::SettingItem) {
            m_brush->SetColor(rgba(0x131B2C, 0.85f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(rr, 5.0f, 5.0f), m_brush.Get());
        }

        if (row.kind == MenuListRow::Kind::Group) {
            const auto& ds = st.data.datasetFor(row.source);
            const auto& g = ds.groups[row.groupIdx];
            int enabledCats = 0;
            for (int ci : g.categoryIndices) if (ds.categories[ci].enabled) ++enabledCats;

            m_brush->SetColor(rgba(g.rgb, 0.95f));
            dc->FillRectangle(D2D1::RectF(rr.left + 3.0f, rr.top + 5.0f, rr.left + 6.0f, rr.bottom - 5.0f), m_brush.Get());

            std::wstring label = (g.expanded ? L"▾ " : L"▸ ") + g.wname;
            if (st.cfg.source == MapSource::Both) {
                label += (row.source == MapSource::Gamersky) ? tr(st, L" [GS]", L" [游民]") : L" [MG]";
            }
            m_brush->SetColor(rgba(0xEDF5FF, 1.0f));
            dc->DrawText(label.c_str(), static_cast<UINT32>(label.size()), m_fontBody.Get(),
                         D2D1::RectF(rr.left + 12.0f, rr.top, rr.right - 68.0f, rr.bottom), m_brush.Get());

            wchar_t cnt[32];
            std::swprintf(cnt, 32, L"%d/%zu", enabledCats, g.categoryIndices.size());
            D2D1_RECT_F br = D2D1::RectF(rr.right - 58.0f, rr.top + 4.0f, rr.right - 6.0f, rr.bottom - 4.0f);
            m_brush->SetColor(enabledCats > 0 ? rgba(0x38E8FF, 0.26f) : rgba(0x192132, 0.90f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), m_brush.Get());
            m_brush->SetColor(enabledCats > 0 ? rgba(0x38E8FF, 1.0f) : rgba(0x6E80A0, 1.0f));
            dc->DrawText(cnt, static_cast<UINT32>(std::wcslen(cnt)), m_fontSmallCenter.Get(), br, m_brush.Get());
        } else if (row.kind == MenuListRow::Kind::Category) {
            const auto& ds = st.data.datasetFor(row.source);
            const auto& c = ds.categories[row.catIdx];
            D2D1_RECT_F cb = D2D1::RectF(rr.left + 16.0f, rr.top + 7.5f, rr.left + 29.0f, rr.top + 20.5f);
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

            renderMarkerIcon(dc, icons, row.source, &c, rr.left + 44.0f, (rr.top + rr.bottom) * 0.5f,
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
        } else if (row.kind == MenuListRow::Kind::SearchResult) {
            if (const Marker* m = st.data.getMarker(row.markerRef)) {
                const Category* cat = st.data.getCategory(row.markerRef);
                bool coll = st.data.progress.isCollected(m->progressKey);
                renderMarkerIcon(dc, icons, row.source, cat, rr.left + 18.0f, (rr.top + rr.bottom) * 0.5f,
                                 8.0f, coll, row.markerRef == st.pinnedMarker);
                m_brush->SetColor(coll ? rgba(0x7D92A8, 0.85f) : rgba(0xFFFFFF, 1.0f));
                dc->DrawText(m->wtitle.c_str(), static_cast<UINT32>(m->wtitle.size()), m_fontSmall.Get(),
                             D2D1::RectF(rr.left + 32.0f, rr.top, rr.right - 58.0f, rr.bottom), m_brush.Get());
                if (tel.valid) {
                    double wx = 0, wy = 0;
                    st.markerWorldPos(*m, wx, wy);
                    std::wstring dstr = formatDist(distanceMeters(tel.wx, tel.wy, wx, wy));
                    m_brush->SetColor(rgba(0x38E8FF, 0.92f));
                    dc->DrawText(dstr.c_str(), static_cast<UINT32>(dstr.size()), m_fontSmallCenter.Get(),
                                 D2D1::RectF(rr.right - 58.0f, rr.top, rr.right - 4.0f, rr.bottom), m_brush.Get());
                }
            }
        } else if (row.kind == MenuListRow::Kind::SettingItem) {
            std::wstring name, val;
            bool on = false;
            int minusBtnId = BTN_NONE;
            int plusBtnId = BTN_NONE;
            wchar_t vbuf[64];
            switch (row.settingId) {
                case SET_UI_LANGUAGE:
                    name = tr(st, L"Language / 界面语言", L"界面语言 / Language"); on = true;
                    val = isEn(st) ? L"English" : L"简体中文"; break;
                case SET_OVERLAY_ENABLED:
                    name = tr(st, L"Native Map Marker Overlay", L"原生世界地图点位覆盖层");
                    on = st.cfg.overlayEnabled; val = on ? tr(st, L"ON", L"开启") : tr(st, L"OFF", L"关闭"); break;
                case SET_DETAIL_ON_HOVER:
                    name = tr(st, L"Show Detail Card on Hover", L"悬停点位自动显示攻略卡");
                    on = st.cfg.showDetailOnHover; val = on ? tr(st, L"ON", L"开启") : tr(st, L"OFF", L"关闭"); break;
                case SET_HIDE_COLLECTED:
                    name = tr(st, L"Hide Collected Markers", L"隐藏已收集的点位");
                    on = st.cfg.hideCollected; val = on ? tr(st, L"ON", L"开启") : tr(st, L"OFF", L"关闭"); break;
                case SET_SHOW_BANNER:
                    name = tr(st, L"Top Status Banner on Map", L"原生地图顶部状态提示条");
                    on = st.cfg.showMapBanner; val = on ? tr(st, L"ON", L"开启") : tr(st, L"OFF", L"关闭"); break;
                case SET_SHOW_NEARBY_HUD:
                    name = tr(st, L"Nearby Collectibles HUD", L"平时游玩显示附近收集提示");
                    on = st.cfg.showNearbyHud; val = on ? tr(st, L"ON", L"开启") : tr(st, L"OFF", L"关闭"); break;
                case SET_SYNC_DELAY_PLUS:
                    name = tr(st, L"Motion Sync Delay ([ / ])", L"移动同步延迟 (键 [ / ])");
                    on = (st.cfg.syncDelayMs != 0);
                    minusBtnId = SET_SYNC_DELAY_MINUS; plusBtnId = SET_SYNC_DELAY_PLUS;
                    std::swprintf(vbuf, 64, L"%dms", st.cfg.syncDelayMs); val = vbuf; break;
                case SET_ICON_SCALE:
                    name = tr(st, L"Marker Icon Scale", L"地图图标尺寸"); on = true;
                    std::swprintf(vbuf, 64, L"%.2fx", st.cfg.iconScale); val = vbuf; break;
                case SET_OVERLAY_OPACITY:
                    name = tr(st, L"Marker Opacity", L"图标透明度"); on = true;
                    std::swprintf(vbuf, 64, L"%.0f%%", st.cfg.overlayOpacity * 100.0f); val = vbuf; break;
                case SET_OFFSET_X_PLUS:
                    name = tr(st, L"World X Offset (±10m)", L"世界坐标 X 微调 (±10m)"); on = (st.cfg.offsetWx != 0.0);
                    minusBtnId = SET_OFFSET_X_MINUS; plusBtnId = SET_OFFSET_X_PLUS;
                    std::swprintf(vbuf, 64, L"%+.0fm", st.cfg.offsetWx); val = vbuf; break;
                case SET_OFFSET_Y_PLUS:
                    name = tr(st, L"World Y Offset (±10m)", L"世界坐标 Y 微调 (±10m)"); on = (st.cfg.offsetWy != 0.0);
                    minusBtnId = SET_OFFSET_Y_MINUS; plusBtnId = SET_OFFSET_Y_PLUS;
                    std::swprintf(vbuf, 64, L"%+.0fm", st.cfg.offsetWy); val = vbuf; break;
                case SET_OFFSET_RESET:
                    name = tr(st, L"Reset Offset & Sync Delay", L"重置偏移与同步延迟默认值");
                    on = false; val = tr(st, L"Reset", L"重置"); break;
                default: break;
            }

            if (minusBtnId != BTN_NONE && plusBtnId != BTN_NONE) {
                m_brush->SetColor(rgba(0xE8F2FF, 1.0f));
                dc->DrawText(name.c_str(), static_cast<UINT32>(name.size()), m_fontSmall.Get(),
                             D2D1::RectF(rr.left + 12.0f, rr.top, rr.right - 118.0f, rr.bottom), m_brush.Get());

                D2D1_RECT_F mr = D2D1::RectF(rr.right - 114.0f, rr.top + 3.0f, rr.right - 90.0f, rr.bottom - 3.0f);
                D2D1_RECT_F vr = D2D1::RectF(rr.right - 88.0f,  rr.top + 3.0f, rr.right - 32.0f, rr.bottom - 3.0f);
                D2D1_RECT_F pr = D2D1::RectF(rr.right - 30.0f,  rr.top + 3.0f, rr.right - 6.0f,  rr.bottom - 3.0f);
                bool rowVisible = (rr.top >= st.listRect.top - 1.0f && rr.bottom <= st.listRect.bottom + 1.0f);
                if (rowVisible) {
                    drawPillButton(dc, st, minusBtnId, mr, L"−", false, ptIn(mr, st.mouseX, st.mouseY), 0x38E8FF);
                    drawPillButton(dc, st, plusBtnId,  pr, L"+", false, ptIn(pr, st.mouseX, st.mouseY), 0x38E8FF);
                }
                m_brush->SetColor(on ? rgba(0x38D9A9, 0.24f) : rgba(0x1B2336, 0.92f));
                dc->FillRoundedRectangle(D2D1::RoundedRect(vr, 4.0f, 4.0f), m_brush.Get());
                m_brush->SetColor(on ? rgba(0x38D9A9, 1.0f) : rgba(0x95A9C8, 1.0f));
                dc->DrawText(val.c_str(), static_cast<UINT32>(val.size()), m_fontSmallCenter.Get(), vr, m_brush.Get());
            } else {
                m_brush->SetColor(rgba(0xE8F2FF, 1.0f));
                dc->DrawText(name.c_str(), static_cast<UINT32>(name.size()), m_fontSmall.Get(),
                             D2D1::RectF(rr.left + 12.0f, rr.top, rr.right - 78.0f, rr.bottom), m_brush.Get());

                D2D1_RECT_F vr = D2D1::RectF(rr.right - 72.0f, rr.top + 4.0f, rr.right - 6.0f, rr.bottom - 4.0f);
                m_brush->SetColor(on ? rgba(0x38D9A9, 0.25f) : rgba(0x1B2336, 0.92f));
                dc->FillRoundedRectangle(D2D1::RoundedRect(vr, 4.0f, 4.0f), m_brush.Get());
                m_brush->SetColor(on ? rgba(0x38D9A9, 1.0f) : rgba(0x95A9C8, 1.0f));
                dc->DrawText(val.c_str(), static_cast<UINT32>(val.size()), m_fontSmallCenter.Get(), vr, m_brush.Get());
            }
        }
    }

    // Scrollbar thumb
    if (st.listMaxScroll > 1.0f) {
        float thumbH = std::max(26.0f, listH * (listH / totalH));
        float thumbY = st.listRect.top + (st.listScroll / st.listMaxScroll) * (listH - thumbH);
        m_brush->SetColor(rgba(0x38E8FF, 0.45f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(st.listRect.right - 5.0f, thumbY, st.listRect.right - 1.0f, thumbY + thumbH),
            2.0f, 2.0f), m_brush.Get());
    }
    dc->PopAxisAlignedClip();

    // Menu Footer: Keyboard & Mouse prompt summary
    m_brush->SetColor(rgba(0x24314A, 1.0f));
    dc->DrawLine(D2D1::Point2F(st.menuRect.left + 10.0f, footR.top),
                 D2D1::Point2F(st.menuRect.right - 10.0f, footR.top), m_brush.Get(), 1.0f);
    std::wstring footTxt = tr(st,
        L"Click map to return · Tab Source · / Search · [/] Sync · N/Esc Close",
        L"点右侧空白返回游戏地图 · Tab 切源 · / 搜索 · [ / ] 同步微调 · N/Esc 关");
    m_brush->SetColor(rgba(0x8FA5C8, 0.95f));
    dc->DrawText(footTxt.c_str(), static_cast<UINT32>(footTxt.size()), m_fontSmallCenter.Get(), footR, m_brush.Get());
}

void UiRenderer::renderDetailCard(ID2D1DeviceContext* dc, OverlayAppState& st, IconAtlasManager& icons,
                                  const PlayerTelemetry& tel) {
    MarkerRef ref = st.activeDetailMarker();
    const Marker* m = st.data.getMarker(ref);
    if (!m) return;
    const Category* cat = st.data.getCategory(ref);
    bool coll = st.data.progress.isCollected(m->progressKey);
    bool isPinned = (ref == st.pinnedMarker);

    float cardW = std::clamp(st.viewW * 0.21f, 320.0f, 390.0f);
    float cardH = st.menuOpen ? 410.0f : 310.0f;
    st.detailRect = D2D1::RectF(st.viewW - cardW - 22.0f, 58.0f, st.viewW - 22.0f, 58.0f + cardH);

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(st.detailRect, 10.0f, 10.0f);
    m_brush->SetColor(rgba(0x0C1220, 0.94f));
    dc->FillRoundedRectangle(rr, m_brush.Get());
    m_brush->SetColor(rgba(cat ? cat->rgb : 0x38E8FF, 0.85f));
    dc->DrawRoundedRectangle(rr, m_brush.Get(), 1.4f);

    float x0 = st.detailRect.left + 14.0f;
    float x1 = st.detailRect.right - 14.0f;
    float y = st.detailRect.top + 14.0f;

    renderMarkerIcon(dc, icons, ref.source, cat, x0 + 13.0f, y + 16.0f, 12.5f, coll, false);

    std::wstring srcTag = (ref.source == MapSource::Gamersky) ? tr(st, L"Gamersky", L"游民星空") : L"MapGenie";
    if (isPinned) srcTag += tr(st, L" · Pinned", L" · 已锁定");
    std::wstring catLine = srcTag + (cat ? (L"  ·  " + cat->wname) : L"");
    m_brush->SetColor(rgba(cat ? cat->rgb : 0x38E8FF, 1.0f));
    dc->DrawText(catLine.c_str(), static_cast<UINT32>(catLine.size()), m_fontSmall.Get(),
                 D2D1::RectF(x0 + 34.0f, y, x1 - 28.0f, y + 16.0f), m_brush.Get());

    if (st.menuOpen && isPinned) {
        D2D1_RECT_F cr = D2D1::RectF(x1 - 24.0f, y - 2.0f, x1, y + 20.0f);
        drawPillButton(dc, st, BTN_DETAIL_UNPIN, cr, L"✕", false, ptIn(cr, st.mouseX, st.mouseY), 0xFF5E7E);
    }

    m_brush->SetColor(rgba(0xFFFFFF, 1.0f));
    dc->DrawText(m->wtitle.c_str(), static_cast<UINT32>(m->wtitle.size()), m_fontTitle.Get(),
                 D2D1::RectF(x0 + 34.0f, y + 16.0f, x1 - 24.0f, y + 38.0f), m_brush.Get());
    y += 44.0f;

    double wx = 0, wy = 0;
    st.markerWorldPos(*m, wx, wy);
    wchar_t meta[128];
    if (isEn(st)) {
        if (tel.valid) {
            std::swprintf(meta, 128, L"Coords (%.0f, %.0f)  ·  Dist %s  ·  %s",
                          wx, wy, formatDist(distanceMeters(tel.wx, tel.wy, wx, wy)).c_str(),
                          coll ? L"Collected ✓" : L"Uncollected");
        } else {
            std::swprintf(meta, 128, L"Coords (%.0f, %.0f)  ·  %s", wx, wy, coll ? L"Collected ✓" : L"Uncollected");
        }
    } else {
        if (tel.valid) {
            std::swprintf(meta, 128, L"坐标 (%.0f, %.0f)   ·   距离 %s   ·   %s",
                          wx, wy, formatDist(distanceMeters(tel.wx, tel.wy, wx, wy)).c_str(),
                          coll ? L"已收集 ✓" : L"未收集");
        } else {
            std::swprintf(meta, 128, L"坐标 (%.0f, %.0f)   ·   %s", wx, wy, coll ? L"已收集 ✓" : L"未收集");
        }
    }
    m_brush->SetColor(coll ? rgba(0x38D9A9, 0.96f) : rgba(0x95B2D6, 0.95f));
    dc->DrawText(meta, static_cast<UINT32>(std::wcslen(meta)), m_fontSmall.Get(),
                 D2D1::RectF(x0, y, x1, y + 18.0f), m_brush.Get());
    y += 22.0f;

    m_brush->SetColor(rgba(0x24314A, 1.0f));
    dc->DrawLine(D2D1::Point2F(x0, y), D2D1::Point2F(x1, y), m_brush.Get(), 1.0f);
    y += 8.0f;

    float bottomReserved = st.menuOpen ? 76.0f : 34.0f;
    D2D1_RECT_F descClip = D2D1::RectF(x0, y, x1, st.detailRect.bottom - bottomReserved - 8.0f);
    dc->PushAxisAlignedClip(descClip, D2D1_ANTIALIAS_MODE_ALIASED);
    std::wstring body = m->wdesc.empty()
        ? tr(st, L"(No extra guide text for this marker. You can mark collected or teleport below.)",
                 L"（该点位暂无文字攻略，可直接标记已收集或传送）")
        : m->wdesc;
    m_brush->SetColor(m->wdesc.empty() ? rgba(0x7083A3, 0.90f) : rgba(0xDCE8F8, 0.96f));
    dc->DrawText(body.c_str(), static_cast<UINT32>(body.size()), m_fontDesc.Get(),
                 D2D1::RectF(descClip.left, descClip.top - st.detailScroll, descClip.right, descClip.top - st.detailScroll + 1200.0f),
                 m_brush.Get());
    dc->PopAxisAlignedClip();

    if (st.menuOpen) {
        float by1 = st.detailRect.bottom - bottomReserved;
        float halfW = (x1 - x0 - 8.0f) * 0.5f;
        D2D1_RECT_F collR = D2D1::RectF(x0, by1, x0 + halfW, by1 + 32.0f);
        D2D1_RECT_F tpR   = D2D1::RectF(x0 + halfW + 8.0f, by1, x1, by1 + 32.0f);
        drawPillButton(dc, st, BTN_DETAIL_COLLECT, collR,
                       coll ? tr(st, L"✓ Collected (C)", L"✓ 已收集 (C)")
                            : tr(st, L"○ Mark Collected (C)", L"○ 标记收集 (C)"),
                       coll, ptIn(collR, st.mouseX, st.mouseY), 0x38D9A9);
        drawPillButton(dc, st, BTN_DETAIL_TELEPORT, tpR,
                       tr(st, L"⚡ Teleport Here (G)", L"⚡ 传送到此处 (G)"),
                       true, ptIn(tpR, st.mouseX, st.mouseY), 0xFF4DA6);

        float by2 = by1 + 38.0f;
        D2D1_RECT_F calR = D2D1::RectF(x0, by2, x1, by2 + 26.0f);
        drawPillButton(dc, st, BTN_DETAIL_ALIGN_PLAYER, calR,
                       tr(st, L"⊕ Calibrate: Align this pin to player position",
                              L"⊕ 微调对齐：将此点对齐至当前玩家坐标"),
                       false, ptIn(calR, st.mouseX, st.mouseY), 0xFFAA3B);
    } else {
        // Non-intrusive quick shortcut hint bar while hovering over native game map
        D2D1_RECT_F hr = D2D1::RectF(x0, st.detailRect.bottom - 30.0f, x1, st.detailRect.bottom - 6.0f);
        m_brush->SetColor(rgba(0x162033, 0.90f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(hr, 5.0f, 5.0f), m_brush.Get());
        wchar_t qh[128];
        if (isEn(st)) {
            std::swprintf(qh, 128, L"[%s] Toggle Collected   ·   [%s] Teleport",
                          MapDataStore::utf8ToWide(st.cfg.quickCollectKeyName).c_str(),
                          MapDataStore::utf8ToWide(st.cfg.quickTeleportKeyName).c_str());
        } else {
            std::swprintf(qh, 128, L"[%s] 标记已收集   ·   [%s] 传送",
                          MapDataStore::utf8ToWide(st.cfg.quickCollectKeyName).c_str(),
                          MapDataStore::utf8ToWide(st.cfg.quickTeleportKeyName).c_str());
        }
        m_brush->SetColor(rgba(0x38E8FF, 0.96f));
        dc->DrawText(qh, static_cast<UINT32>(std::wcslen(qh)), m_fontSmallCenter.Get(), hr, m_brush.Get());
    }
}

void UiRenderer::renderNearbyHud(ID2D1DeviceContext* dc, OverlayAppState& st, IconAtlasManager& icons,
                                 const PlayerTelemetry& tel) {
    struct NearItem {
        MarkerRef ref;
        double dist;
        double dx, dy;
    };
    std::vector<NearItem> nearItems;
    nearItems.reserve(64);

    auto scanDs = [&](const Dataset& ds) {
        if (!ds.loaded) return;
        for (int i = 0; i < static_cast<int>(ds.markers.size()); ++i) {
            const auto& m = ds.markers[i];
            if (m.catIndex >= 0 && !ds.categories[m.catIndex].enabled) continue;
            if (st.data.progress.isCollected(m.progressKey)) continue;
            double wx = 0, wy = 0;
            st.markerWorldPos(m, wx, wy);
            double dx = wx - tel.wx;
            double dy = wy - tel.wy;
            double d = std::hypot(dx, dy);
            if (d <= 450.0) {
                nearItems.push_back({{ds.source, i}, d, dx, dy});
            }
        }
    };
    if (st.cfg.source == MapSource::Gamersky || st.cfg.source == MapSource::Both) scanDs(st.data.gamersky);
    if (st.cfg.source == MapSource::MapGenie || st.cfg.source == MapSource::Both) scanDs(st.data.mapgenie);
    if (nearItems.empty()) return;

    std::sort(nearItems.begin(), nearItems.end(), [](const NearItem& a, const NearItem& b) { return a.dist < b.dist; });
    int showN = std::min(3, static_cast<int>(nearItems.size()));

    float w = 270.0f;
    float h = 28.0f + showN * 28.0f + 8.0f;
    D2D1_RECT_F r = D2D1::RectF(st.viewW - w - 20.0f, 20.0f, st.viewW - 20.0f, 20.0f + h);
    m_brush->SetColor(rgba(0x0B101C, 0.80f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(r, 9.0f, 9.0f), m_brush.Get());
    m_brush->SetColor(rgba(0x38E8FF, 0.60f));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(r, 9.0f, 9.0f), m_brush.Get(), 1.1f);

    std::wstring nearTitle = tr(st, L"Nearby Collectibles", L"附近未收集点位");
    m_brush->SetColor(rgba(0x38E8FF, 0.95f));
    dc->DrawText(nearTitle.c_str(), static_cast<UINT32>(nearTitle.size()), m_fontSmall.Get(),
                 D2D1::RectF(r.left + 12.0f, r.top + 4.0f, r.right - 12.0f, r.top + 24.0f), m_brush.Get());

    for (int i = 0; i < showN; ++i) {
        const auto& it = nearItems[i];
        const Marker* m = st.data.getMarker(it.ref);
        const Category* cat = st.data.getCategory(it.ref);
        if (!m) continue;
        float ry = r.top + 28.0f + i * 28.0f;
        renderMarkerIcon(dc, icons, it.ref.source, cat, r.left + 20.0f, ry + 13.0f, 8.0f, false, false, 0.95f);
        m_brush->SetColor(rgba(0xEDF5FF, 0.95f));
        dc->DrawText(m->wtitle.c_str(), static_cast<UINT32>(m->wtitle.size()), m_fontSmall.Get(),
                     D2D1::RectF(r.left + 34.0f, ry, r.right - 60.0f, ry + 26.0f), m_brush.Get());
        std::wstring ds = formatDist(it.dist);
        m_brush->SetColor(rgba(0x38D9A9, 0.95f));
        dc->DrawText(ds.c_str(), static_cast<UINT32>(ds.size()), m_fontSmallCenter.Get(),
                     D2D1::RectF(r.right - 58.0f, ry, r.right - 6.0f, ry + 26.0f), m_brush.Get());
    }
}

void UiRenderer::renderToast(ID2D1DeviceContext* dc, const OverlayAppState& st) {
    float tw = std::clamp(static_cast<float>(st.toastText.size()) * 14.0f + 44.0f, 200.0f, 540.0f);
    float tx = (st.viewW - tw) * 0.5f;
    float ty = 54.0f;
    D2D1_RECT_F tr = D2D1::RectF(tx, ty, tx + tw, ty + 34.0f);
    D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(tr, 17.0f, 17.0f);
    float a = static_cast<float>(std::min(1.0, st.toastTimer * 2.0));
    m_brush->SetColor(rgba(0x0E1626, 0.94f * a));
    dc->FillRoundedRectangle(trr, m_brush.Get());
    m_brush->SetColor(rgba(0x38E8FF, 0.90f * a));
    dc->DrawRoundedRectangle(trr, m_brush.Get(), 1.3f);
    m_brush->SetColor(rgba(0xFFFFFF, a));
    dc->DrawText(st.toastText.c_str(), static_cast<UINT32>(st.toastText.size()), m_fontBodyCenter.Get(), tr, m_brush.Get());
}

}  // namespace lmap
