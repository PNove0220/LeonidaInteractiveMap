#include <windows.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <wrl/client.h>
#include <xinput.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include "../src/app_state.h"
#include "../src/tile_manager.h"
#include "../src/ui_renderer.h"

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, #expr); \
        return 1; \
    } \
} while (0)

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

#ifdef LEONIDA_ASSETS_DIR
    std::filesystem::path assetsDir = std::filesystem::u8path(LEONIDA_ASSETS_DIR);
#else
    std::filesystem::path assetsDir = std::filesystem::current_path() / "assets";
#endif
    if (argc > 1 && argv[1] && argv[1][0]) {
        assetsDir = std::filesystem::u8path(argv[1]);
    }
    std::filesystem::path tmpIni = std::filesystem::temp_directory_path() / "leonidamap_test.ini";

    // 1. Test Config, ui_language & Pad combos
    lmap::Config cfg;
    cfg.parseCombos();
    CHECK(cfg.bigMapKey == 'N');
    CHECK(cfg.minimapKey == 'O');
    CHECK(cfg.bigMapPad.mask == (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_DPAD_DOWN));
    CHECK(cfg.minimapPad.mask == (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_DPAD_UP));
    cfg.uiLanguage = lmap::UiLanguage::En;
    CHECK(cfg.save(tmpIni));
    lmap::Config cfg2;
    CHECK(cfg2.load(tmpIni));
    CHECK(cfg2.bigMapKey == 'N');
    CHECK(cfg2.uiLanguage == lmap::UiLanguage::En);
    CHECK(std::fabs(cfg2.cal.ax - cfg.cal.ax) < 1e-12);
    std::filesystem::remove(tmpIni);
    std::printf("[PASS] Config INI, ui_language & PadCombo parsing\n");

    // 2. Test Coordinate round-trip & Vice City landmark sanity
    double tx = 0, ty = 0, wx = 0, wy = 0;
    cfg.cal.worldToTile01(1572.0, 1304.8, tx, ty);
    CHECK(tx > 0.5 && tx < 0.8 && ty > 0.3 && ty < 0.7);
    cfg.cal.tile01ToWorld(tx, ty, wx, wy);
    CHECK(std::fabs(wx - 1572.0) < 0.01 && std::fabs(wy - 1304.8) < 0.01);
    std::printf("[PASS] Coordinate calibration round-trip (tx=%.5f, ty=%.5f)\n", tx, ty);

    // 3. Test real Gamersky + MapGenie JSON load, search, spatial query, & progress save
    lmap::OverlayAppState st;
    st.baseDir = assetsDir;
    st.cfg = cfg;
    CHECK(st.data.loadAll(assetsDir));
    CHECK(st.data.gamersky.loaded && st.data.gamersky.markers.size() > 4000);
    CHECK(st.data.gamersky.groups.size() >= 10 && st.data.gamersky.categories.size() >= 100);
    CHECK(st.data.mapgenie.loaded && st.data.mapgenie.markers.size() > 4000);
    CHECK(st.data.mapgenie.groups.size() >= 15 && st.data.mapgenie.categories.size() >= 140);
    CHECK(st.data.mapgenie.regions.size() >= 100);
    std::printf("[PASS] Datasets loaded: Gamersky=%zu markers/%zu cats, MapGenie=%zu markers/%zu cats/%zu regions\n",
                st.data.gamersky.markers.size(), st.data.gamersky.categories.size(),
                st.data.mapgenie.markers.size(), st.data.mapgenie.categories.size(),
                st.data.mapgenie.regions.size());

    // Spatial query check around Vice City
    std::vector<int> qres;
    st.data.gamersky.queryRect(0.50, 0.45, 0.70, 0.65, qres);
    CHECK(!qres.empty());
    std::printf("[PASS] Spatial grid query returned %zu markers in Vice City box\n", qres.size());

    // Chinese & English search check
    std::vector<lmap::MarkerRef> sres;
    st.data.search(lmap::MapSource::Gamersky, "火烈鸟", 0.0, 0.0, false, sres, 50);
    CHECK(!sres.empty());
    std::printf("[PASS] Chinese search '火烈鸟' returned %zu results\n", sres.size());
    st.data.search(lmap::MapSource::MapGenie, "ATM", 0.0, 0.0, false, sres, 50);
    CHECK(!sres.empty());
    std::printf("[PASS] English search 'ATM' returned %zu results\n", sres.size());

    // Toggle collected & persist check (using temp path)
    st.data.progressPath = std::filesystem::temp_directory_path() / "leonidamap_test_progress.json";
    lmap::MarkerRef m0{lmap::MapSource::Gamersky, 0};
    CHECK(st.data.toggleCollected(m0) == true);
    CHECK(st.data.isCollected(m0) == true);
    lmap::ProgressStore ps2;
    CHECK(ps2.load(st.data.progressPath));
    CHECK(ps2.isCollected(st.data.getMarker(m0)->progressKey));
    std::filesystem::remove(st.data.progressPath);
    std::printf("[PASS] Collected progress toggle & JSON round-trip\n");

    // 4. Test Headless D3D11 + Direct2D + WIC + TileManager + UiRenderer render (Minimap & Big Map)
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDev;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3dCtx;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                   D3D11_SDK_VERSION, &d3dDev, &fl, &d3dCtx);
    CHECK(SUCCEEDED(hr));
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev;
    CHECK(SUCCEEDED(d3dDev.As(&dxgiDev)));

    Microsoft::WRL::ComPtr<ID2D1Factory1> d2dFactory;
    D2D1_FACTORY_OPTIONS opts{};
    CHECK(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                      &opts, reinterpret_cast<void**>(d2dFactory.GetAddressOf()))));
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDev;
    CHECK(SUCCEEDED(d2dFactory->CreateDevice(dxgiDev.Get(), &d2dDev)));
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> d2dCtx;
    CHECK(SUCCEEDED(d2dDev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dCtx)));

    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> rt;
    CHECK(SUCCEEDED(d2dCtx->CreateBitmap(D2D1::SizeU(1920, 1080), nullptr, 0, bp, &rt)));
    d2dCtx->SetTarget(rt.Get());

    lmap::TileManager tiles;
    CHECK(tiles.init(assetsDir, d2dCtx.Get(), false));
    CHECK(tiles.baseMap(lmap::MapTheme::Day) != nullptr);
    CHECK(tiles.baseMap(lmap::MapTheme::Night) != nullptr);
    CHECK(tiles.gamerskyAtlas() != nullptr);
    CHECK(tiles.mapgenieAtlas() != nullptr);
    std::printf("[PASS] WIC decoded all 4 assets (day_base, night_base, gamersky_atlas, mapgenie_atlas)\n");

    lmap::UiRenderer ui;
    CHECK(ui.init(d2dFactory.Get(), d2dCtx.Get()));

    lmap::PlayerTelemetry tel{};
    tel.valid = true;
    tel.wx = 1572.0;
    tel.wy = 1304.8;
    tel.wz = 12.0;
    tel.pedHeadingRad = 0.6f;
    tel.camHeadingRad = 0.6f;
    tel.waypointActive = true;
    tel.wpWx = -1000.0;
    tel.wpWy = 800.0;

    // Render Minimap mode
    st.bigMapOpen = false;
    ui.render(d2dCtx.Get(), st, tiles, tel, 1920.0f, 1080.0f);

    // Render Big Map mode with detail card open & Gamersky + MapGenie + Both + Gamepad + ZH/EN
    st.bigMapOpen = true;
    st.selectedMarker = {lmap::MapSource::Gamersky, 0};
    st.cfg.source = lmap::MapSource::Gamersky;
    st.cfg.uiLanguage = lmap::UiLanguage::Zh;
    ui.render(d2dCtx.Get(), st, tiles, tel, 1920.0f, 1080.0f);
    CHECK(!st.buttons.empty());
    bool foundLangBtn = false;
    for (const auto& b : st.buttons) if (b.id == lmap::BTN_LANG_TOGGLE) foundLangBtn = true;
    CHECK(foundLangBtn);

    st.cfg.uiLanguage = lmap::UiLanguage::En;
    st.cfg.source = lmap::MapSource::MapGenie;
    st.selectedMarker = {lmap::MapSource::MapGenie, 0};
    st.usingGamepad = true;
    ui.render(d2dCtx.Get(), st, tiles, tel, 1920.0f, 1080.0f);

    st.cfg.source = lmap::MapSource::Both;
    ui.render(d2dCtx.Get(), st, tiles, tel, 1920.0f, 1080.0f);

    ui.shutdown();
    tiles.shutdown();
    CoUninitialize();
    std::printf("[PASS] Direct2D offscreen render passed for Minimap + BigMap (Gamersky/MapGenie/Both/Gamepad)\n");
    return 0;
}
