#include "vicehook_dyn.h"
#include <cstdarg>
#include <cstdio>

namespace vh {

namespace {
Api g_api;

template <typename Fn>
void loadProc(HMODULE mod, const char* name, Fn& out) {
    out = reinterpret_cast<Fn>(GetProcAddress(mod, name));
}
}  // namespace

Api& api() { return g_api; }

bool resolveViceHook() {
    if (g_api.resolved) return true;
    HMODULE mod = GetModuleHandleW(L"ViceHook.dll");
    if (!mod) mod = GetModuleHandleW(L"vicehook.dll");
    if (!mod) return false;

    loadProc(mod, "scriptRegister", g_api.scriptRegister);
    loadProc(mod, "scriptUnregister", g_api.scriptUnregister);
    loadProc(mod, "scriptWait", g_api.scriptWait);
    loadProc(mod, "nativeInit", g_api.nativeInit);
    loadProc(mod, "nativePush64", g_api.nativePush64);
    loadProc(mod, "nativeCall", g_api.nativeCall);
    loadProc(mod, "nativeExists", g_api.nativeExists);
    loadProc(mod, "keyboardHandlerRegister", g_api.keyboardHandlerRegister);
    loadProc(mod, "keyboardHandlerUnregister", g_api.keyboardHandlerUnregister);
    loadProc(mod, "blockGameInput", g_api.blockGameInput);
    loadProc(mod, "getPadState", g_api.getPadState);
    loadProc(mod, "gameInView", g_api.gameInView);
    loadProc(mod, "showNotification", g_api.showNotification);
    loadProc(mod, "logLine", g_api.logLine);
    loadProc(mod, "getHookVersion", g_api.getHookVersion);
    loadProc(mod, "getGameVersion", g_api.getGameVersion);
    loadProc(mod, "getGameBase", g_api.getGameBase);

    g_api.resolved = (g_api.scriptRegister && g_api.scriptWait && g_api.nativeInit && g_api.nativeCall);
    return g_api.resolved;
}

void log(const char* fmt, ...) {
    char buf[1024];
    int n = std::snprintf(buf, sizeof(buf), "[LeonidaMap] ");
    if (n < 0) n = 0;
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf + n, sizeof(buf) - static_cast<size_t>(n), fmt, args);
    va_end(args);
    if (g_api.logLine) {
        g_api.logLine(buf);
    } else {
        OutputDebugStringA(buf);
        OutputDebugStringA("\n");
    }
}

void notify(const std::string& utf8) {
    if (g_api.showNotification) {
        g_api.showNotification(utf8.c_str());
    }
    log("%s", utf8.c_str());
}

}  // namespace vh
