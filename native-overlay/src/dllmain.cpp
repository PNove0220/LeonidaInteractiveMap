#include <windows.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include "overlay_window.h"
#include "shared_state.h"
#include "vicehook_dyn.h"

namespace {

HMODULE g_module = nullptr;
lmap::SharedBridge g_bridge;
lmap::OverlayWindow g_overlay;
std::atomic<bool> g_registered{false};

std::filesystem::path resolvePluginDataDir(HMODULE mod) {
    wchar_t pathBuf[MAX_PATH * 2] = {};
    DWORD len = GetModuleFileNameW(mod, pathBuf, static_cast<DWORD>(std::size(pathBuf)));
    std::filesystem::path modPath = (len > 0) ? std::filesystem::path(pathBuf) : std::filesystem::current_path();
    // Share the LeonidaMap data/icons/progress folder beside the .asi!
    return modPath.parent_path() / "LeonidaMap";
}

void onViceHookKey(DWORD key, WORD /*repeats*/, BYTE /*scanCode*/, BOOL /*isExtended*/,
                   BOOL /*isWithAlt*/, BOOL wasDownBefore, BOOL isUpNow) {
    if (isUpNow || wasDownBefore) return;
    const auto& cfg = g_overlay.config();
    if (cfg.menuKey != 0 && key == cfg.menuKey) {
        g_bridge.toggleMenuRequested.store(true, std::memory_order_release);
    } else if (cfg.overlayToggleKey != 0 && key == cfg.overlayToggleKey) {
        g_bridge.toggleOverlayRequested.store(true, std::memory_order_release);
    } else if (g_bridge.nativeMapOpen.load(std::memory_order_relaxed) &&
               !g_bridge.menuOpen.load(std::memory_order_relaxed)) {
        if (cfg.quickCollectKey != 0 && key == cfg.quickCollectKey) {
            g_bridge.quickCollectRequested.store(true, std::memory_order_release);
        } else if (cfg.quickTeleportKey != 0 && key == cfg.quickTeleportKey) {
            g_bridge.quickTeleportRequested.store(true, std::memory_order_release);
        } else if (key == VK_TAB) {
            g_bridge.quickSourceRequested.store(true, std::memory_order_release);
        } else if (key == VK_OEM_4) {
            g_bridge.syncDelayNudge.fetch_sub(1, std::memory_order_relaxed);
        } else if (key == VK_OEM_6) {
            g_bridge.syncDelayNudge.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

void executeSafeTeleport(const lmap::TeleportRequest& req) {
    using namespace vh::natives;
    bool en = (g_overlay.config().uiLanguage == lmap::UiLanguage::En);
    vh::Ped ped = playerPedId();
    if (!ped.valid() || !doesEntityExist(ped)) {
        vh::notify(en ? "LeonidaNativeMap: Cannot teleport (player ped not ready)"
                      : "LeonidaNativeMap: 无法传送（未检测到玩家角色）");
        return;
    }

    vh::Entity target = ped;
    if (isPedSittingInAnyVehicle(ped)) {
        vh::Vehicle veh = getVehiclePedIsUsing(ped, FALSE);
        if (veh.valid() && doesEntityExist(veh)) {
            target = veh;
        }
    }

    float x = static_cast<float>(req.wx);
    float y = static_cast<float>(req.wy);

    vh::Vector3 holdPos{x, y, 45.0f, 0.0f};
    freezeEntityPosition(target, TRUE);
    requestCollisionAtCoord(holdPos);
    setEntityCoordsNoOffset(target, holdPos, FALSE, FALSE, FALSE, 0.0f);

    float groundZ = 0.0f;
    bool foundGround = false;
    DWORD startTick = GetTickCount();
    const float probeHeights[] = {600.0f, 350.0f, 180.0f, 90.0f, 45.0f, 20.0f, 5.0f};

    for (int frame = 0; frame < 95 && !g_bridge.shutdownRequested.load(); ++frame) {
        vh::wait(0);
        requestCollisionAtCoord(holdPos);
        for (float hz : probeHeights) {
            float gz = 0.0f;
            vh::Vector3 normal{};
            vh::Vector3 probe{x, y, hz, 0.0f};
            if (getGroundZAndNormal(probe, &gz, &normal) && std::isfinite(gz) && gz > -20.0f && gz < 1200.0f) {
                groundZ = gz;
                foundGround = true;
                break;
            }
        }
        if (foundGround && (hasCollisionLoadedAroundEntity(target) || frame >= 18)) break;
        if (GetTickCount() - startTick > 2200) break;
    }

    float finalZ = foundGround ? (groundZ + 1.2f) : 45.0f;
    vh::Vector3 finalPos{x, y, finalZ, 0.0f};
    setEntityCoordsNoOffset(target, finalPos, FALSE, FALSE, FALSE, 0.0f);
    freezeEntityPosition(target, FALSE);

    char msg[256];
    std::snprintf(msg, sizeof(msg),
                  en ? "Teleported to %s (%.0f, %.0f, Z=%.1f)"
                     : "已传送至 %s (%.0f, %.0f, Z=%.1f)",
                  req.label.c_str(), x, y, finalZ);
    vh::notify(msg);
}

void scriptMain() {
    using namespace vh::natives;
    uint64_t ticks = 0;

    g_bridge.gameBase = vh::api().getGameBase ? vh::api().getGameBase() : nullptr;
    g_bridge.gameVersion = vh::api().getGameVersion ? vh::api().getGameVersion() : 0u;

    auto dataDir = resolvePluginDataDir(g_module);
    vh::log("Initializing LeonidaNativeMap v1.0 (base=0x%llX build=%u data=%s)",
            reinterpret_cast<unsigned long long>(g_bridge.gameBase),
            g_bridge.gameVersion,
            dataDir.string().c_str());
    g_overlay.start(g_module, dataDir, &g_bridge);

    bool hasCamRot = vh::nativeAvailable(ID_GET_GAMEPLAY_CAM_ROT);
    bool hasFade   = vh::nativeAvailable(ID_IS_SCREEN_FADED_OUT);
    bool hasSpeed  = vh::nativeAvailable(ID_GET_ENTITY_SPEED);
    bool hasInVeh  = vh::nativeAvailable(ID_IS_PED_SITTING_IN_ANY_VEHICLE);

    while (!g_bridge.shutdownRequested.load(std::memory_order_relaxed)) {
        ++ticks;

        // 1. While Control Menu is open, block keyboard input to the game (controller untouched)
        if (g_bridge.menuOpen.load(std::memory_order_acquire)) {
            if (vh::api().blockGameInput) {
                vh::api().blockGameInput(vh::BLOCK_KEYBOARD);
            }
        }

        // 2. Process pending teleport request
        lmap::TeleportRequest tp{};
        if (g_bridge.takeTeleport(tp)) {
            executeSafeTeleport(tp);
        }

        // 3. Read player telemetry
        lmap::PlayerTelemetry tel{};
        tel.tickCount = ticks;
        tel.screenFadedOut = hasFade ? (isScreenFadedOut() != FALSE) : false;

        vh::Ped ped = playerPedId();
        if (ped.valid() && doesEntityExist(ped)) {
            vh::Vector3 pos = getEntityCoords(ped, FALSE);
            if (std::isfinite(pos.x) && std::isfinite(pos.y)) {
                tel.valid = true;
                tel.wx = pos.x;
                tel.wy = pos.y;
                tel.wz = pos.z;
                tel.pedHeadingRad = getEntityHeading(ped);
                tel.camHeadingRad = hasCamRot ? getGameplayCamRot(2).z : tel.pedHeadingRad;
                tel.speedMs = hasSpeed ? getEntitySpeed(ped) : 0.0f;
                tel.inVehicle = hasInVeh ? (isPedSittingInAnyVehicle(ped) != FALSE) : false;
            }
        }

        g_bridge.updateTelemetry(tel);
        vh::wait(0);
    }
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID lpReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_module = hModule;

        if (!vh::resolveViceHook()) {
            OutputDebugStringA("[LeonidaNativeMap] ViceHook.dll not found; plugin inactive.\n");
            return TRUE;
        }

        if (vh::api().keyboardHandlerRegister) {
            vh::api().keyboardHandlerRegister(onViceHookKey);
        }
        vh::api().scriptRegister(hModule, scriptMain);
        g_registered.store(true, std::memory_order_release);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_bridge.shutdownRequested.store(true, std::memory_order_release);
        if (g_registered.exchange(false)) {
            if (vh::api().keyboardHandlerUnregister) {
                vh::api().keyboardHandlerUnregister(onViceHookKey);
            }
            if (vh::api().scriptUnregister) {
                vh::api().scriptUnregister(g_module);
            }
        }
        if (lpReserved == nullptr) {
            g_overlay.stop(true);
        }
    }
    return TRUE;
}
