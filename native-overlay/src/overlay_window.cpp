#include "overlay_window.h"
#include "vicehook_dyn.h"
#include <windowsx.h>
#include <algorithm>
#include <chrono>

namespace lmap {

namespace {
constexpr wchar_t kOverlayClassName[] = L"LeonidaNativeMapOverlayWndClass";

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
    if (wcsstr(cls, L"ViceHook") != nullptr || wcsstr(cls, L"Leonida") != nullptr) return TRUE;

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
    m_state.iniPath = baseDir / "LeonidaNativeMap.ini";
    m_state.cfg.load(m_state.iniPath);

    m_cleanupDone.store(false, std::memory_order_release);
    m_thread = std::thread([this]() { threadMain(); });
}

void OverlayWindow::stop(bool insideDllMain) {
    if (!m_running.exchange(false)) return;
    if (m_hwnd) {
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
    }
    if (insideDllMain) {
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
    wc.style = CS_HREDRAW | CS_VREDRAW;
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
    m_hwnd = CreateWindowExW(exStyle, kOverlayClassName, L"LeonidaNativeMapOverlay",
                             WS_POPUP, 0, 0, m_width, m_height,
                             nullptr, nullptr, m_hInst, this);
    return m_hwnd != nullptr;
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
        if (FAILED(hr)) return false;
    }

    if (FAILED(m_d3dDevice.As(&m_dxgiDevice))) return false;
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
    scDesc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

    m_swapChainFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    if (FAILED(factory->CreateSwapChainForComposition(m_dxgiDevice.Get(), &scDesc, nullptr, &m_swapChain))) {
        scDesc.Flags = 0;
        m_swapChainFlags = 0;
        if (FAILED(factory->CreateSwapChainForComposition(m_dxgiDevice.Get(), &scDesc, nullptr, &m_swapChain))) {
            return false;
        }
    }

    if (m_swapChainFlags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) {
        Microsoft::WRL::ComPtr<IDXGISwapChain2> sc2;
        if (SUCCEEDED(m_swapChain.As(&sc2))) {
            sc2->SetMaximumFrameLatency(1);
            m_frameLatencyWaitable = sc2->GetFrameLatencyWaitableObject();
        }
    }

    if (FAILED(DCompositionCreateDevice(m_dxgiDevice.Get(), IID_PPV_ARGS(&m_dcompDevice)))) return false;
    if (FAILED(m_dcompDevice->CreateTargetForHwnd(m_hwnd, TRUE, &m_dcompTarget))) return false;
    if (FAILED(m_dcompDevice->CreateVisual(&m_dcompVisual))) return false;
    m_dcompVisual->SetContent(m_swapChain.Get());
    m_dcompTarget->SetRoot(m_dcompVisual.Get());
    m_dcompDevice->Commit();

    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                 &opts, reinterpret_cast<void**>(m_d2dFactory.GetAddressOf())))) return false;
    if (FAILED(m_d2dFactory->CreateDevice(m_dxgiDevice.Get(), &m_d2dDevice))) return false;
    if (FAILED(m_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_d2dCtx))) return false;

    if (!resizeSwapChain(m_width, m_height)) return false;

    m_icons.init(m_state.baseDir, m_d2dCtx.Get());
    m_ui.init(m_d2dFactory.Get(), m_d2dCtx.Get());
    return true;
}

bool OverlayWindow::resizeSwapChain(int width, int height) {
    if (!m_swapChain || !m_d2dCtx) return false;
    m_width = std::max(64, width);
    m_height = std::max(64, height);

    m_d2dCtx->SetTarget(nullptr);
    m_d2dTarget.Reset();

    if (FAILED(m_swapChain->ResizeBuffers(2, static_cast<UINT>(m_width), static_cast<UINT>(m_height),
                                          DXGI_FORMAT_B8G8R8A8_UNORM, m_swapChainFlags))) return false;

    Microsoft::WRL::ComPtr<IDXGISurface> surface;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;

    UINT dpi = GetDpiForWindow(m_hwnd);
    if (dpi < 72 || dpi > 384) dpi = 96;
    m_dpi = static_cast<float>(dpi);

    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        m_dpi, m_dpi);
    if (FAILED(m_d2dCtx->CreateBitmapFromDxgiSurface(surface.Get(), &bp, &m_d2dTarget))) return false;

    m_d2dCtx->SetTarget(m_d2dTarget.Get());
    m_d2dCtx->SetDpi(m_dpi, m_dpi);
    return true;
}

void OverlayWindow::releaseGraphics() {
    m_ui.shutdown();
    m_icons.shutdown();
    if (m_frameLatencyWaitable) {
        CloseHandle(m_frameLatencyWaitable);
        m_frameLatencyWaitable = nullptr;
    }
    m_swapChainFlags = 0;
    m_latencyTokenConsumed = false;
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

void OverlayWindow::setMenuMode(bool open) {
    if (m_state.menuOpen == open) return;
    m_state.menuOpen = open;
    m_state.searchFocused = false;
    if (m_bridge) {
        m_bridge->menuOpen.store(open, std::memory_order_release);
    }

    if (!m_hwnd) return;
    LONG_PTR ex = GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
    if (open) {
        ex &= ~(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
        ex |= WS_EX_TOPMOST;
        SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, ex);
        ShowWindow(m_hwnd, SW_SHOW);
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
        SetForegroundWindow(m_hwnd);
        SetFocus(m_hwnd);
        m_visible = true;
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

    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    bool ourProcActive = (fgPid == GetCurrentProcessId()) && !IsIconic(m_gameHwnd);

    if (!ourProcActive && m_state.menuOpen) {
        setMenuMode(false);
    }

    bool needDraw = m_state.nativeMap.active || m_state.menuOpen ||
                    m_state.cfg.showNearbyHud || m_state.toastTimer > 0.0;
    bool shouldShow = ourProcActive && needDraw;
    if (shouldShow != m_visible) {
        ShowWindow(m_hwnd, shouldShow ? (m_state.menuOpen ? SW_SHOW : SW_SHOWNOACTIVATE) : SW_HIDE);
        m_visible = shouldShow;
    }
    if (!shouldShow) return;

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

    m_state.data.loadAll(m_state.baseDir);
    if (m_bridge) {
        m_mapCam.init(m_bridge->gameBase, m_bridge->gameVersion);
    }
    m_input.setCallbacks([this](bool open) { setMenuMode(open); });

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

    vh::log("LeonidaNativeMap overlay ready (%dx%d, DPI=%.0f, waitable=%d, syncDelay=%dms). Menu=%s, Toggle=%s",
            m_width, m_height, m_dpi, m_frameLatencyWaitable ? 1 : 0, m_state.cfg.syncDelayMs,
            m_state.cfg.menuKeyName.c_str(), m_state.cfg.overlayToggleKeyName.c_str());

    auto lastTime = std::chrono::steady_clock::now();
    MSG msg{};
    while (m_running.load() && (!m_bridge || !m_bridge->shutdownRequested.load())) {
        // Wait for previous flip scanout BEFORE sampling camera so our matrix timestamp has minimal jitter
        if (m_visible && m_frameLatencyWaitable && !m_latencyTokenConsumed) {
            if (WaitForSingleObjectEx(m_frameLatencyWaitable, 50, TRUE) == WAIT_OBJECT_0) {
                m_latencyTokenConsumed = true;
            }
        }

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
        double nowSec = std::chrono::duration<double>(now.time_since_epoch()).count();
        double dt = std::chrono::duration<double>(now - lastTime).count();
        dt = std::clamp(dt, 0.001, 0.05);
        lastTime = now;

        // Read live GTA VI native world map camera with tear-free check + latency compensation
        m_mapCam.pollSynced(nowSec, m_state.cfg.syncDelayMs, m_state.nativeMap);
        if (m_bridge) {
            m_bridge->nativeMapOpen.store(m_state.nativeMap.active, std::memory_order_relaxed);
        }

        syncToGameWindow();

        PlayerTelemetry tel = m_bridge ? m_bridge->readTelemetry() : PlayerTelemetry{};
        if (m_bridge) {
            m_input.updateFrame(m_state, *m_bridge, tel, m_gameHwnd, m_dpi, dt);
        }

        if (m_visible && m_d2dCtx && m_swapChain) {
            float viewW = static_cast<float>(m_width) * (96.0f / m_dpi);
            float viewH = static_cast<float>(m_height) * (96.0f / m_dpi);
            m_ui.render(m_d2dCtx.Get(), m_state, m_icons, tel, viewW, viewH);
            HRESULT hr = m_swapChain->Present(1, 0);
            if (SUCCEEDED(hr)) {
                m_latencyTokenConsumed = false;
            } else if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
                initGraphics(m_width, m_height);
            }
        } else {
            Sleep(16);
        }
    }

    if (m_state.menuOpen) setMenuMode(false);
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
            if (m_state.menuOpen) {
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_MOUSEMOVE:
            if (m_state.menuOpen) {
                m_input.onMouseMove(m_state, pxToDip(GET_X_LPARAM(lParam)), pxToDip(GET_Y_LPARAM(lParam)));
                return 0;
            }
            break;
        case WM_LBUTTONDOWN:
            if (m_state.menuOpen && m_bridge) {
                m_input.onLButtonDown(m_state, *m_bridge, m_bridge->readTelemetry(),
                                      pxToDip(GET_X_LPARAM(lParam)), pxToDip(GET_Y_LPARAM(lParam)));
                return 0;
            }
            break;
        case WM_MOUSEWHEEL:
            if (!m_state.menuOpen && m_state.nativeMap.active &&
                m_gameHwnd && m_gameHwnd != hwnd && IsWindow(m_gameHwnd)) {
                // Preserve the wheel delta and screen coordinates for the game map.
                PostMessageW(m_gameHwnd, WM_MOUSEWHEEL, wParam, lParam);
                return 0;
            }
            if (m_state.menuOpen) {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ScreenToClient(hwnd, &pt);
                m_input.onMouseWheel(m_state, pxToDip(pt.x), pxToDip(pt.y), GET_WHEEL_DELTA_WPARAM(wParam));
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (m_state.menuOpen && m_bridge) {
                m_input.onKeyDown(m_state, *m_bridge, m_bridge->readTelemetry(), wParam);
                return 0;
            }
            break;
        case WM_CHAR:
            if (m_state.menuOpen) {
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
