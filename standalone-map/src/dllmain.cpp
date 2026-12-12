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
vh::Entity g_frozenEntity{};

std::filesystem::path resolvePluginDataDir(HMODULE mod) {
    wchar_t pathBuf[MAX_PATH * 2] = {};
    DWORD len = GetModuleFileNameW(mod, pathBuf, static_cast<DWORD>(std::size(pathBuf)));
    std::filesystem::path modPath = (len > 0) ? std::filesystem::path(pathBuf) : std::filesystem::current_path();
    return modPath.parent_path() / "LeonidaMap";
}

void onViceHookKey(DWORD key, WORD /*repeats*/, BYTE /*scanCode*/, BOOL /*isExtended*/,
                   BOOL /*isWithAlt*/, BOOL wasDownBefore, BOOL isUpNow) {
    if (isUpNow || wasDownBefore) return;
    const auto& cfg = g_overlay.config();
    if (cfg.bigMapKey != 0 && key == cfg.bigMapKey) {
        g_bridge.toggleBigMapRequested.store(true, std::memory_order_release);
    } else if (cfg.minimapKey != 0 && key == cfg.minimapKey) {
        g_bridge.toggleMinimapRequested.store(true, std::memory_order_release);
    }
}

void unfreezeIfNeeded() {
    if (g_frozenEntity.valid()) {
        if (vh::natives::doesEntityExist(g_frozenEntity)) {
            vh::natives::freezeEntityPosition(g_frozenEntity, FALSE);
        }
        g_frozenEntity = {};
    }
}

void executeSafeTeleport(const lmap::TeleportRequest& req) {
    using namespace vh::natives;
    bool en = (g_overlay.config().uiLanguage == lmap::UiLanguage::En);
    vh::Ped ped = playerPedId();
    if (!ped.valid() || !doesEntityExist(ped)) {
        vh::notify(en ? "LeonidaMap: Cannot teleport (player ped not ready)"
                      : "LeonidaMap: 无法传送（未检测到玩家角色）");
        return;
    }

    unfreezeIfNeeded();

    vh::Entity target = ped;
    if (isPedSittingInAnyVehicle(ped)) {
        vh::Vehicle veh = getVehiclePedIsUsing(ped, FALSE);
        if (veh.valid() && doesEntityExist(veh)) {
            target = veh;
        }
    }

    float x = static_cast<float>(req.wx);
    float y = static_cast<float>(req.wy);

    // Hold safely at 45m while collision streams in, then probe ground Z cleanly (proven GTA VI pattern)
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
        if (foundGround && (hasCollisionLoadedAroundEntity(target) || frame >= 18)) {
            break;
        }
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

    // Start overlay thread outside DllMain loader lock
    auto dataDir = resolvePluginDataDir(g_module);
    vh::log("Initializing LeonidaMapOverlay v1.0 (data: %s)", dataDir.string().c_str());
    g_overlay.start(g_module, dataDir, &g_bridge);

    bool hasCamRot = vh::nativeAvailable(ID_GET_GAMEPLAY_CAM_ROT);
    bool hasWpAct  = vh::nativeAvailable(ID_IS_WAYPOINT_ACTIVE);
    bool hasWpPos  = vh::nativeAvailable(ID_GET_WAYPOINT_COORDS);
    bool hasFade   = vh::nativeAvailable(ID_IS_SCREEN_FADED_OUT);
    bool hasSpeed  = vh::nativeAvailable(ID_GET_ENTITY_SPEED);
    bool hasInVeh  = vh::nativeAvailable(ID_IS_PED_SITTING_IN_ANY_VEHICLE);

    vh::log("Script fiber active (ViceHook 0x%06X, game %u)",
            vh::api().getHookVersion ? vh::api().getHookVersion() : 0u,
            vh::api().getGameVersion ? vh::api().getGameVersion() : 0u);

    while (!g_bridge.shutdownRequested.load(std::memory_order_relaxed)) {
        ++ticks;

        // 1. Poll merged controller state (Xbox XInput + PlayStation DualSense/DS4 via larp SDL3)
        if (vh::api().getPadState) {
            vh::VhPad p{};
            BOOL ok = vh::api().getPadState(&p);
            g_bridge.updatePad(p, ok != FALSE);
        }

        // 2. Block game input & optionally freeze player while Big Map is open
        bool mapOpen = g_bridge.bigMapOpen.load(std::memory_order_acquire);
        if (mapOpen) {
            if (vh::api().blockGameInput) {
                vh::api().blockGameInput(vh::BLOCK_KEYBOARD | vh::BLOCK_PAD_NAV);
            }
            if (g_bridge.freezeOnBigMap.load(std::memory_order_relaxed)) {
                vh::Ped ped = playerPedId();
                if (ped.valid() && doesEntityExist(ped)) {
                    vh::Entity target = ped;
                    if (hasInVeh && isPedSittingInAnyVehicle(ped)) {
                        vh::Vehicle veh = getVehiclePedIsUsing(ped, FALSE);
                        if (veh.valid() && doesEntityExist(veh)) target = veh;
                    }
                    if (g_frozenEntity != target) {
                        unfreezeIfNeeded();
                        freezeEntityPosition(target, TRUE);
                        g_frozenEntity = target;
                    }
                }
            } else {
                unfreezeIfNeeded();
            }
        } else {
            unfreezeIfNeeded();
        }

        // 3. Process pending teleport request from overlay
        lmap::TeleportRequest tp{};
        if (g_bridge.takeTeleport(tp)) {
            executeSafeTeleport(tp);
        }

        // 4. Read player & waypoint telemetry
        lmap::PlayerTelemetry tel{};
        tel.tickCount = ticks;
        tel.gameInView = vh::api().gameInView ? (vh::api().gameInView() != FALSE) : true;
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
                if (hasCamRot) {
                    vh::Vector3 crot = getGameplayCamRot(2);
                    tel.camHeadingRad = crot.z;
                } else {
                    tel.camHeadingRad = tel.pedHeadingRad;
                }
                tel.speedMs = hasSpeed ? getEntitySpeed(ped) : 0.0f;
                tel.inVehicle = hasInVeh ? (isPedSittingInAnyVehicle(ped) != FALSE) : false;
            }
        }

        if (hasWpAct && hasWpPos && isWaypointActive()) {
            vh::Vector3 wp = getWaypointCoords();
            if (std::isfinite(wp.x) && std::isfinite(wp.y) && (wp.x != 0.0f || wp.y != 0.0f)) {
                tel.waypointActive = true;
                tel.wpWx = wp.x;
                tel.wpWy = wp.y;
            }
        }

        g_bridge.updateTelemetry(tel);
        vh::wait(0);
    }

    unfreezeIfNeeded();
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID lpReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_module = hModule;

        if (!vh::resolveViceHook()) {
            OutputDebugStringA("[LeonidaMap] ViceHook.dll not found in process; plugin inactive.\n");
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
