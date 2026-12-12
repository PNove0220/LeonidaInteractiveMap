#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace lmap {

struct PlayerTelemetry {
    bool valid = false;
    double wx = 0.0;
    double wy = 0.0;
    double wz = 0.0;
    float pedHeadingRad = 0.0f;
    float camHeadingRad = 0.0f;
    float speedMs = 0.0f;
    bool inVehicle = false;
    bool screenFadedOut = false;
    uint64_t tickCount = 0;
};

struct TeleportRequest {
    bool pending = false;
    double wx = 0.0;
    double wy = 0.0;
    std::string label;
};

struct SharedBridge {
    void* gameBase = nullptr;
    uint32_t gameVersion = 0;

    std::mutex telemetryMtx;
    PlayerTelemetry telemetry;

    std::mutex tpMtx;
    TeleportRequest tpReq;

    std::atomic<bool> menuOpen{false};
    std::atomic<bool> nativeMapOpen{false};
    std::atomic<bool> toggleMenuRequested{false};
    std::atomic<bool> toggleOverlayRequested{false};
    std::atomic<bool> quickCollectRequested{false};
    std::atomic<bool> quickTeleportRequested{false};
    std::atomic<bool> quickSourceRequested{false};
    std::atomic<int>  syncDelayNudge{0};  // +/- steps from '[' and ']' hotkeys
    std::atomic<bool> shutdownRequested{false};

    void updateTelemetry(const PlayerTelemetry& t) {
        std::lock_guard<std::mutex> lk(telemetryMtx);
        telemetry = t;
    }

    PlayerTelemetry readTelemetry() {
        std::lock_guard<std::mutex> lk(telemetryMtx);
        return telemetry;
    }

    void requestTeleport(double wx, double wy, const std::string& label) {
        std::lock_guard<std::mutex> lk(tpMtx);
        tpReq.pending = true;
        tpReq.wx = wx;
        tpReq.wy = wy;
        tpReq.label = label;
    }

    bool takeTeleport(TeleportRequest& out) {
        std::lock_guard<std::mutex> lk(tpMtx);
        if (!tpReq.pending) return false;
        out = tpReq;
        tpReq.pending = false;
        return true;
    }
};

}  // namespace lmap
