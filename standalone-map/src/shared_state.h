#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include "vicehook_dyn.h"

namespace lmap {

struct PlayerTelemetry {
    bool valid = false;
    double wx = 0.0;
    double wy = 0.0;
    double wz = 0.0;
    float pedHeadingRad = 0.0f;  // Raw GTA VI heading
    float camHeadingRad = 0.0f;  // Raw GTA VI gameplay cam Z rotation
    float speedMs = 0.0f;
    bool inVehicle = false;
    bool waypointActive = false;
    double wpWx = 0.0;
    double wpWy = 0.0;
    bool gameInView = true;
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
    std::mutex telemetryMtx;
    PlayerTelemetry telemetry;

    std::mutex padMtx;
    vh::VhPad pad{};
    bool padConnected = false;

    std::mutex tpMtx;
    TeleportRequest tpReq;

    std::atomic<bool> bigMapOpen{false};
    std::atomic<bool> minimapVisible{true};
    std::atomic<bool> freezeOnBigMap{true};
    std::atomic<bool> toggleBigMapRequested{false};
    std::atomic<bool> toggleMinimapRequested{false};
    std::atomic<bool> shutdownRequested{false};

    void updateTelemetry(const PlayerTelemetry& t) {
        std::lock_guard<std::mutex> lk(telemetryMtx);
        telemetry = t;
    }

    PlayerTelemetry readTelemetry() {
        std::lock_guard<std::mutex> lk(telemetryMtx);
        return telemetry;
    }

    void updatePad(const vh::VhPad& p, bool connected) {
        std::lock_guard<std::mutex> lk(padMtx);
        pad = p;
        padConnected = connected;
    }

    bool readPad(vh::VhPad& out) {
        std::lock_guard<std::mutex> lk(padMtx);
        out = pad;
        return padConnected;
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
