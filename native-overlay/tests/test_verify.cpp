#include <windows.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include "../src/app_state.h"
#include "../src/native_map_cam.h"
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
    std::filesystem::path tmpIni = std::filesystem::temp_directory_path() / "leonidanativemap_test.ini";

    // 1. Config INI, ui_language & sync_delay_ms round-trip tests (pure KB/M, no gamepad)
    lmap::Config cfg;
    cfg.parseKeys();
    CHECK(cfg.menuKey == 'N');
    CHECK(cfg.overlayToggleKey == 'O');
    CHECK(cfg.quickCollectKey == 'C');
    CHECK(cfg.quickTeleportKey == 'G');
    CHECK(cfg.syncDelayMs == 40);
    cfg.syncDelayMs = 55;
    cfg.uiLanguage = lmap::UiLanguage::En;
    CHECK(cfg.save(tmpIni));
    lmap::Config cfg2;
    CHECK(cfg2.load(tmpIni));
    CHECK(cfg2.menuKey == 'N');
    CHECK(cfg2.syncDelayMs == 55);
    CHECK(cfg2.uiLanguage == lmap::UiLanguage::En);
    std::filesystem::remove(tmpIni);
    std::printf("[PASS] Config INI, ui_language & sync_delay_ms persistence (KB/M only)\n");

    // 2. Native MapCam 4-matrix FullComposite projection math test (matches 0x144F1D350 + 0x142A7D600)
    lmap::Mat4Col id{};
    for (int i = 0; i < 4; ++i) id.c[i][i] = 1.0f;

    auto makePanSnap = [&](float cx, float cy) {
        lmap::Mat4Col mView = id;
        mView.c[3][0] = -cx;
        mView.c[3][1] = -cy;
        lmap::Mat4Col mProj = id;
        mProj.c[0][0] = 0.25f;
        mProj.c[1][1] = -0.25f;
        lmap::Mat4Col mScr = id;
        mScr.c[3][0] = 960.0f;
        mScr.c[3][1] = 540.0f;

        lmap::NativeMapSnapshot s{};
        s.active = true;
        s.vpW = 1920.0f;
        s.vpH = 1080.0f;
        s.zPlane = 10.0f;
        s.camCenterX = cx;
        s.camCenterY = cy;
        s.fullComposite = lmap::NativeMapCamReader::computeFullComposite(id, mView, mProj, mScr);
        return s;
    };

    lmap::NativeMapSnapshot snap = makePanSnap(1000.0f, 500.0f);
    float nx = 0.0f, ny = 0.0f;
    CHECK(snap.projectWorldToNorm(1000.0, 500.0, 10.0, nx, ny));
    CHECK(std::fabs(nx - 0.5f) < 1e-5f && std::fabs(ny - 0.5f) < 1e-5f);
    CHECK(snap.projectWorldToNorm(1400.0, 900.0, 10.0, nx, ny));
    CHECK(std::fabs(nx - (1060.0f / 1920.0f)) < 1e-5f);
    CHECK(std::fabs(ny - (440.0f / 1080.0f)) < 1e-5f);
    std::printf("[PASS] Native grcViewport 4-matrix projection math verified (exact match)\n");

    // 3. CameraSyncBuffer motion-sync tests (keyframe dedup, positive delay lerp, resting anchor, negative extrap + stop decay)
    {
        lmap::CameraSyncBuffer buf;
        // Game pans at 45 FPS (~22ms/frame), +100m in X per game frame; overlay polls every 8ms
        auto s0 = makePanSnap(1000.0f, 500.0f);
        auto s1 = makePanSnap(1100.0f, 500.0f);
        auto s2 = makePanSnap(1200.0f, 500.0f);
        auto s3 = makePanSnap(1300.0f, 500.0f);

        buf.push(1.000, s0);
        buf.push(1.008, s0);  // duplicate same game frame -> must NOT create staircase entry
        buf.push(1.016, s0);
        buf.push(1.022, s1);
        buf.push(1.030, s1);
        buf.push(1.044, s2);
        buf.push(1.066, s3);
        CHECK(buf.size() == 4);

        // Positive delay: at now=1.066 with delay=33ms -> targetT=1.033 (exact midpoint between s1@1.022 and s2@1.044)
        lmap::NativeMapSnapshot out{};
        CHECK(buf.sample(1.066, 33, out));
        CHECK(std::fabs(out.camCenterX - 1150.0f) < 0.5f);
        CHECK(out.projectWorldToNorm(1150.0, 500.0, 10.0, nx, ny));
        CHECK(std::fabs(nx - 0.5f) < 1e-4f);

        // Zero delay: returns freshest keyframe immediately
        CHECK(buf.sample(1.066, 0, out));
        CHECK(std::fabs(out.camCenterX - 1300.0f) < 1e-4f);

        // Negative delay (-11ms) while actively moving: extrapolates half a frame ahead (1350.0)
        CHECK(buf.sample(1.066, -11, out));
        CHECK(std::fabs(out.camCenterX - 1350.0f) < 1.0f);

        // Once stopped (age > 2.6 * dt), negative delay settles cleanly to exact resting position (1300.0)
        CHECK(buf.sample(1.140, -11, out));
        CHECK(std::fabs(out.camCenterX - 1300.0f) < 1e-4f);

        // Resting anchor test: idle for 2 seconds, then starts panning to s4@3.140
        buf.push(3.124, s3);  // last seen stationary
        auto s4 = makePanSnap(1400.0f, 500.0f);
        buf.push(3.140, s4);
        // Sample at now=3.172 with delay=40ms -> targetT=3.132 (midpoint between anchor@3.124 and s4@3.140)
        CHECK(buf.sample(3.172, 40, out));
        CHECK(std::fabs(out.camCenterX - 1350.0f) < 1.0f);
    }
    std::printf("[PASS] CameraSyncBuffer latency compensation, dedup, resting anchor & stop-decay verified\n");

    // 4. Load Gamersky + MapGenie datasets
    lmap::OverlayAppState st;
    st.baseDir = assetsDir;
    st.cfg = cfg;
    st.nativeMap = snap;
    CHECK(st.data.loadAll(assetsDir));
    CHECK(st.data.gamersky.markers.size() > 4000);
    CHECK(st.data.mapgenie.markers.size() > 4000);
    std::printf("[PASS] Datasets loaded: Gamersky=%zu markers, MapGenie=%zu markers\n",
                st.data.gamersky.markers.size(), st.data.mapgenie.markers.size());

    // 5. Headless Direct2D + WIC IconAtlas + Native Overlay + 3-Tab Control Menu render test
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDev;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3dCtx;
    D3D_FEATURE_LEVEL fl{};
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                                      D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                      D3D11_SDK_VERSION, &d3dDev, &fl, &d3dCtx)));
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

    lmap::IconAtlasManager icons;
    CHECK(icons.init(assetsDir, d2dCtx.Get()));
    CHECK(icons.gamerskyAtlas() != nullptr && icons.mapgenieAtlas() != nullptr);
    std::printf("[PASS] WIC decoded Gamersky & MapGenie icon atlases\n");

    lmap::UiRenderer ui;
    CHECK(ui.init(d2dFactory.Get(), d2dCtx.Get()));

    lmap::PlayerTelemetry tel{};
    tel.valid = true;
    tel.wx = 1000.0;
    tel.wy = 500.0;
    tel.wz = 12.0;

    // Test passive native-map pin projection & hover card
    st.menuOpen = false;
    st.hoveredMarker = {lmap::MapSource::Gamersky, 0};
    ui.render(d2dCtx.Get(), st, icons, tel, 1920.0f, 1080.0f);
    CHECK(!st.visiblePins.empty());
    std::printf("[PASS] Native map projection rendered %zu visible markers in viewport\n", st.visiblePins.size());

    // Test Control Menu across all 3 tabs in BOTH Chinese and English (including language & +/- sync delay buttons)
    st.menuOpen = true;
    st.pinnedMarker = {lmap::MapSource::Gamersky, 0};
    bool foundSyncMinus = false, foundSyncPlus = false, foundLangBtn = false;
    for (int lang = 0; lang < 2; ++lang) {
        st.cfg.uiLanguage = (lang == 0) ? lmap::UiLanguage::Zh : lmap::UiLanguage::En;
        for (int t = 0; t < 3; ++t) {
            st.activeTab = static_cast<lmap::MenuTab>(t);
            ui.render(d2dCtx.Get(), st, icons, tel, 1920.0f, 1080.0f);
            CHECK(!st.buttons.empty());
            for (const auto& b : st.buttons) {
                if (b.id == lmap::BTN_LANG_TOGGLE) foundLangBtn = true;
                if (t == 2 && b.id == lmap::SET_SYNC_DELAY_MINUS) foundSyncMinus = true;
                if (t == 2 && b.id == lmap::SET_SYNC_DELAY_PLUS) foundSyncPlus = true;
            }
        }
    }
    CHECK(foundSyncMinus && foundSyncPlus && foundLangBtn);

    // Test optional nearby gameplay HUD
    st.nativeMap.active = false;
    st.menuOpen = false;
    st.cfg.showNearbyHud = true;
    ui.render(d2dCtx.Get(), st, icons, tel, 1920.0f, 1080.0f);

    ui.shutdown();
    icons.shutdown();
    CoUninitialize();
    std::printf("[PASS] All Direct2D render passes succeeded (NativeMap + 3-Tab Menu + DetailCard + NearbyHUD)\n");
    return 0;
}
