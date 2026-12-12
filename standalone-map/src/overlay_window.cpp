#include "overlay_window.h"
#include "vicehook_dyn.h"
#include <windowsx.h>
#include <algorithm>
#include <chrono>

namespace lmap {

namespace {
constexpr wchar_t kOverlayClassName[] = L"LeonidaMapOverlayWindowClass";

struct FindGameCtx {
    DWORD pid = 0;
    HWND exclude = nullptr;
    HWND sgaMatch = nullptr;
    HWND bestFallback = nullptr;
    LONG bestArea = 0;
};

BOOL CALLBACK enumWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<FindGameCtx*>(lParam);
    if (hwnd == ctx->exclude || !IsWindowVisible(hwnd)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;

    wchar_t cls[128] = {};
    GetClassNameW(hwnd, cls, 128);
    if (_wcsicmp(cls, L"sgaWindowClass") == 0) {
        ctx->sgaMatch = hwnd;
        return FALSE;
    }
    // Skip ViceHook's own overlay or tiny utility windows
    if (wcsstr(cls, L"ViceHook") != nullptr) return TRUE;

    RECT rc{};
    if (GetClientRect(hwnd, &rc)) {
        LONG area = (rc.right - rc.left) * (rc.bottom - rc.top);
        if (area > ctx->bestArea && (rc.right - rc.left) >= 640 && (rc.bottom - rc.top) >= 360) {
            ctx->bestArea = area;
            ctx->bestFallback = hwnd;
        }
    }
    return TRUE;
}
}  // namespace

void OverlayWindow::start(HINSTANCE hInst, const std::filesystem::path& baseDir, SharedBridge* bridge) {
    if (m_running.exchange(true)) return;
    m_hInst = hInst;
    m_bridge = bridge;
    m_state.baseDir = baseDir;
    m_state.iniPath = baseDir / "LeonidaMap.ini";
    m_state.cfg.load(m_state.iniPath);

    if (m_bridge) {
        m_bridge->minimapVisible.store(m_state.cfg.minimapEnabled, std::memory_order_relaxed);
        m_bridge->freezeOnBigMap.store(m_state.cfg.freezeOnBigMap, std::memory_order_relaxed);
    }

    m_cleanupDone.store(false, std::memory_order_release);
    m_thread = std::thread([this]() { threadMain(); });
}

void OverlayWindow::stop(bool insideDllMain) {
    if (!m_running.exchange(false)) return;
    if (m_hwnd) {
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
    }
    if (insideDllMain) {
        // Wait for GPU/HWND teardown without joining under Windows loader lock
        for (int i = 0; i < 100 && !m_cleanupDone.load(std::memory_order_acquire); ++i) {
            Sleep(5);
        }
        if (m_thread.joinable()) m_thread.detach();
    } else {
        if (m_thread.joinable()) m_thread.join();
    }
}

HWND OverlayWindow::findGameWindow() const {
    if (m_gameHwnd && IsWindow(m_gameHwnd) && IsWindowVisible(m_gameHwnd)) {
        return m_gameHwnd;
    }
    FindGameCtx ctx{};
    ctx.pid = GetCurrentProcessId();
    ctx.exclude = m_hwnd;
    EnumWindows(enumWindowsProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.sgaMatch ? ctx.sgaMatch : ctx.bestFallback;
}

bool OverlayWindow::createOverlayHwnd() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = wndProcStatic;
    wc.hInstance = m_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kOverlayClassName;

    m_wndClass = RegisterClassExW(&wc);
    if (!m_wndClass && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        vh::log("RegisterClassExW failed: %lu", GetLastError());
        return false;
    }

    DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
                    WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
    m_hwnd = CreateWindowExW(exStyle, kOverlayClassName, L"LeonidaMapOverlay",
                             WS_POPUP, 0, 0, m_width, m_height,
                             nullptr, nullptr, m_hInst, this);
    if (!m_hwnd) {
        vh::log("CreateWindowExW failed: %lu", GetLastError());
        return false;
    }
    return true;
}

bool OverlayWindow::initGraphics(int width, int height) {
    releaseGraphics();
    m_width = std::max(64, width);
    m_height = std::max(64, height);

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL outLevel{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                   levels, 2, D3D11_SDK_VERSION,
                                   &m_d3dDevice, &outLevel, &m_d3dCtx);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                               levels, 2, D3D11_SDK_VERSION,
                               &m_d3dDevice, &outLevel, &m_d3dCtx);
        if (FAILED(hr)) {
            vh::log("D3D11CreateDevice failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }
    }

    hr = m_d3dDevice.As(&m_dxgiDevice);
    if (FAILED(hr)) return false;

    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    if (FAILED(m_dxgiDevice->GetAdapter(&adapter))) return false;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) return false;

    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width = static_cast<UINT>(m_width);
    scDesc.Height = static_cast<UINT>(m_height);
    scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.SampleDesc.Count = 1;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = 2;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    scDesc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    scDesc.Scaling = DXGI_SCALING_STRETCH;

    hr = factory->CreateSwapChainForComposition(m_dxgiDevice.Get(), &scDesc, nullptr, &m_swapChain);
    if (FAILED(hr)) {
        vh::log("CreateSwapChainForComposition failed: 0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    // Bind DirectComposition visual to our transparent WS_EX_NOREDIRECTIONBITMAP window
    hr = DCompositionCreateDevice(m_dxgiDevice.Get(), IID_PPV_ARGS(&m_dcompDevice));
    if (FAILED(hr)) {
        vh::log("DCompositionCreateDevice failed: 0x%08X", static_cast<unsigned>(hr));
        return false;
    }
    hr = m_dcompDevice->CreateTargetForHwnd(m_hwnd, TRUE, &m_dcompTarget);
    if (FAILED(hr)) return false;
    hr = m_dcompDevice->CreateVisual(&m_dcompVisual);
    if (FAILED(hr)) return false;
    m_dcompVisual->SetContent(m_swapChain.Get());
    m_dcompTarget->SetRoot(m_dcompVisual.Get());
    m_dcompDevice->Commit();

    // Direct2D 1.1 device & context
    D2D1_FACTORY_OPTIONS opts{};
    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                           &opts, reinterpret_cast<void**>(m_d2dFactory.GetAddressOf()));
    if (FAILED(hr)) return false;
    hr = m_d2dFactory->CreateDevice(m_dxgiDevice.Get(), &m_d2dDevice);
    if (FAILED(hr)) return false;
    hr = m_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_d2dCtx);
    if (FAILED(hr)) return false;

    if (!resizeSwapChain(m_width, m_height)) return false;

    m_tiles.init(m_state.baseDir, m_d2dCtx.Get(), m_state.cfg.onlineHdTiles);
    m_ui.init(m_d2dFactory.Get(), m_d2dCtx.Get());
    return true;
}

bool OverlayWindow::resizeSwapChain(int width, int height) {
    if (!m_swapChain || !m_d2dCtx) return false;
    m_width = std::max(64, width);
    m_height = std::max(64, height);

    m_d2dCtx->SetTarget(nullptr);
    m_d2dTarget.Reset();

    HRESULT hr = m_swapChain->ResizeBuffers(2, static_cast<UINT>(m_width), static_cast<UINT>(m_height),
                                            DXGI_FORMAT_B8G8R8A8_UNORM, 0);
    if (FAILED(hr)) return false;

    Microsoft::WRL::ComPtr<IDXGISurface> surface;
    hr = m_swapChain->GetBuffer(0, IID_PPV_ARGS(&surface));
    if (FAILED(hr)) return false;

    UINT dpi = GetDpiForWindow(m_hwnd);
    if (dpi < 72 || dpi > 384) dpi = 96;
    m_dpi = static_cast<float>(dpi);

    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        m_dpi, m_dpi);
    hr = m_d2dCtx->CreateBitmapFromDxgiSurface(surface.Get(), &bp, &m_d2dTarget);
    if (FAILED(hr)) return false;

    m_d2dCtx->SetTarget(m_d2dTarget.Get());
    m_d2dCtx->SetDpi(m_dpi, m_dpi);
    return true;
}

void OverlayWindow::releaseGraphics() {
    m_ui.shutdown();
    m_tiles.shutdown();
    m_d2dTarget.Reset();
    m_d2dCtx.Reset();
    m_d2dDevice.Reset();
    m_d2dFactory.Reset();
    m_dcompVisual.Reset();
    m_dcompTarget.Reset();
    m_dcompDevice.Reset();
    m_swapChain.Reset();
    m_dxgiDevice.Reset();
    m_d3dCtx.Reset();
    m_d3dDevice.Reset();
}

void OverlayWindow::setBigMapMode(bool open) {
    if (m_state.bigMapOpen == open) return;
    m_state.bigMapOpen = open;
    m_state.dragging = false;
    m_state.searchFocused = false;
    if (m_bridge) {
        m_bridge->bigMapOpen.store(open, std::memory_order_release);
    }

    if (!m_hwnd) return;
    LONG_PTR ex = GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
    if (open) {
        ex &= ~(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
        ex |= WS_EX_TOPMOST;
        SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, ex);
        ShowWindow(m_hwnd, SW_SHOW);
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
        // Taking focus causes larp's sgaWindowClass to get WM_KILLFOCUS -> automatically unclips & shows OS cursor!
        SetForegroundWindow(m_hwnd);
        SetFocus(m_hwnd);
        m_visible = true;

        // Center on player on first open (or snap gently)
        if (m_bridge) {
            auto tel = m_bridge->readTelemetry();
            if (tel.valid && !m_state.camInitialized) {
                m_state.cfg.cal.worldToTile01(tel.wx, tel.wy, m_state.camTx, m_state.camTy);
                m_state.zoom = 12.2;
                m_state.camInitialized = true;
            }
        }
    } else {
        ex |= (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST);
        SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, ex);
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        if (m_gameHwnd && IsWindow(m_gameHwnd)) {
            SetForegroundWindow(m_gameHwnd);
        }
    }
}

void OverlayWindow::syncToGameWindow() {
    m_gameHwnd = findGameWindow();
    if (!m_gameHwnd || !m_hwnd) return;

    // Check if our process (game OR our overlay) is foreground & game isn't minimized
    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    bool ourProcActive = (fgPid == GetCurrentProcessId()) && !IsIconic(m_gameHwnd);

    // If user Alt-Tab'd away while Big Map was open, cleanly close Big Map mode
    if (!ourProcActive && m_state.bigMapOpen) {
        setBigMapMode(false);
    }

    bool shouldShow = ourProcActive && (m_state.bigMapOpen || m_state.cfg.minimapEnabled);
    if (shouldShow != m_visible) {
        ShowWindow(m_hwnd, shouldShow ? (m_state.bigMapOpen ? SW_SHOW : SW_SHOWNOACTIVATE) : SW_HIDE);
        m_visible = shouldShow;
    }
    if (!shouldShow) return;

    // Align strictly to the game window's client area on screen
    RECT cr{};
    if (!GetClientRect(m_gameHwnd, &cr)) return;
    POINT tl{cr.left, cr.top};
    POINT br{cr.right, cr.bottom};
    ClientToScreen(m_gameHwnd, &tl);
    ClientToScreen(m_gameHwnd, &br);

    int w = std::max(64, static_cast<int>(br.x - tl.x));
    int h = std::max(64, static_cast<int>(br.y - tl.y));

    RECT cur{};
    GetWindowRect(m_hwnd, &cur);
    if (cur.left != tl.x || cur.top != tl.y || (cur.right - cur.left) != w || (cur.bottom - cur.top) != h) {
        SetWindowPos(m_hwnd, HWND_TOPMOST, tl.x, tl.y, w, h,
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        if (w != m_width || h != m_height) {
            resizeSwapChain(w, h);
        }
    }
}

void OverlayWindow::threadMain() {
    struct DoneGuard {
        std::atomic<bool>& flag;
        ~DoneGuard() { flag.store(true, std::memory_order_release); }
    } doneGuard{m_cleanupDone};

    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    // Load map JSON datasets on this worker thread (never stalls game startup)
    m_state.data.loadAll(m_state.baseDir);

    m_input.setCallbacks([this](bool open) { setBigMapMode(open); });

    // Wait briefly for larp's game window to appear
    for (int i = 0; i < 150 && m_running.load(); ++i) {
        m_gameHwnd = findGameWindow();
        if (m_gameHwnd) break;
        Sleep(100);
    }
    if (!m_running.load()) {
        CoUninitialize();
        return;
    }

    if (!createOverlayHwnd()) {
        CoUninitialize();
        return;
    }

    RECT cr{};
    int initW = 1920, initH = 1080;
    if (m_gameHwnd && GetClientRect(m_gameHwnd, &cr)) {
        initW = std::max(640, static_cast<int>(cr.right - cr.left));
        initH = std::max(360, static_cast<int>(cr.bottom - cr.top));
    }

    if (!initGraphics(initW, initH)) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
        CoUninitialize();
        return;
    }

    vh::log("Overlay ready (%dx%d, DPI=%.0f). BigMap=%s / %s, Minimap=%s / %s",
            m_width, m_height, m_dpi,
            m_state.cfg.bigMapKeyName.c_str(), m_state.cfg.bigMapPadName.c_str(),
            m_state.cfg.minimapKeyName.c_str(), m_state.cfg.minimapPadName.c_str());

    auto lastTime = std::chrono::steady_clock::now();
    MSG msg{};
    while (m_running.load() && (!m_bridge || !m_bridge->shutdownRequested.load())) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                m_running.store(false);
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!m_running.load()) break;

        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - lastTime).count();
        dt = std::clamp(dt, 0.001, 0.05);
        lastTime = now;

        syncToGameWindow();

        PlayerTelemetry tel = m_bridge ? m_bridge->readTelemetry() : PlayerTelemetry{};
        if (m_bridge) {
            m_input.updateFrame(m_state, *m_bridge, tel, dt);
        }

        if (m_visible && m_d2dCtx && m_swapChain) {
            m_tiles.pumpUploads(m_d2dCtx.Get(), m_state.bigMapOpen ? 6 : 2);
            float viewW = static_cast<float>(m_width) * (96.0f / m_dpi);
            float viewH = static_cast<float>(m_height) * (96.0f / m_dpi);
            m_ui.render(m_d2dCtx.Get(), m_state, m_tiles, tel, viewW, viewH);
            HRESULT hr = m_swapChain->Present(1, 0);
            if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
                initGraphics(m_width, m_height);
            }
        } else {
            Sleep(16);
        }
    }

    if (m_state.bigMapOpen) setBigMapMode(false);
    releaseGraphics();
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_wndClass) {
        UnregisterClassW(kOverlayClassName, m_hInst);
        m_wndClass = 0;
    }
    CoUninitialize();
    m_cleanupDone.store(true, std::memory_order_release);
}

LRESULT CALLBACK OverlayWindow::wndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    OverlayWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<OverlayWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->wndProc(hwnd, msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT OverlayWindow::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto pxToDip = [this](int px) -> float { return static_cast<float>(px) * (96.0f / m_dpi); };

    switch (msg) {
        case WM_CLOSE:
            m_running.store(false);
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        case WM_SETCURSOR:
            if (m_state.bigMapOpen) {
                SetCursor(LoadCursorW(nullptr, m_state.dragging ? IDC_SIZEALL : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_MOUSEMOVE:
            if (m_state.bigMapOpen) {
                m_input.onMouseMove(m_state, pxToDip(GET_X_LPARAM(lParam)), pxToDip(GET_Y_LPARAM(lParam)));
                return 0;
            }
            break;
        case WM_LBUTTONDOWN:
            if (m_state.bigMapOpen && m_bridge) {
                SetCapture(hwnd);
                m_input.onLButtonDown(m_state, *m_bridge, m_bridge->readTelemetry(),
                                      pxToDip(GET_X_LPARAM(lParam)), pxToDip(GET_Y_LPARAM(lParam)));
                return 0;
            }
            break;
        case WM_LBUTTONUP:
            if (m_state.bigMapOpen && m_bridge) {
                ReleaseCapture();
                m_input.onLButtonUp(m_state, *m_bridge, m_bridge->readTelemetry(),
                                    pxToDip(GET_X_LPARAM(lParam)), pxToDip(GET_Y_LPARAM(lParam)));
                return 0;
            }
            break;
        case WM_LBUTTONDBLCLK:
            if (m_state.bigMapOpen) {
                m_input.onLButtonDblClick(m_state, pxToDip(GET_X_LPARAM(lParam)), pxToDip(GET_Y_LPARAM(lParam)));
                return 0;
            }
            break;
        case WM_RBUTTONDOWN:
            if (m_state.bigMapOpen && m_bridge) {
                m_input.onRButtonDown(m_state, *m_bridge,
                                      pxToDip(GET_X_LPARAM(lParam)), pxToDip(GET_Y_LPARAM(lParam)));
                return 0;
            }
            break;
        case WM_MOUSEWHEEL:
            if (m_state.bigMapOpen) {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ScreenToClient(hwnd, &pt);
                m_input.onMouseWheel(m_state, pxToDip(pt.x), pxToDip(pt.y), GET_WHEEL_DELTA_WPARAM(wParam));
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (m_state.bigMapOpen && m_bridge) {
                m_input.onKeyDown(m_state, *m_bridge, m_bridge->readTelemetry(), wParam);
                return 0;
            }
            break;
        case WM_CHAR:
            if (m_state.bigMapOpen) {
                m_input.onChar(m_state, static_cast<wchar_t>(wParam));
                return 0;
            }
            break;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace lmap
