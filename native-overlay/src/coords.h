#pragma once
#include <cmath>

namespace lmap {

struct Calibration {
    // Default calibrated from 99 inlier landmarks across Leonida (Gamersky & MapGenie identical tile grid).
    // Maps GTA VI world (wx, wy) <-> normalized [0, 1] inside Web Mercator z=8 tile (127, 127).
    double ax = 3.0496009474e-05;
    double bx = 0.61589673;
    double ay = -3.0489054678e-05;
    double by = 0.52436612;

    void worldToTile01(double wx, double wy, double& tx, double& ty) const {
        tx = ax * wx + bx;
        ty = ay * wy + by;
    }

    void tile01ToWorld(double tx, double ty, double& wx, double& wy) const {
        wx = (tx - bx) / ax;
        wy = (ty - by) / ay;
    }

    // Shift offset so that given world (wx, wy) maps exactly to target (tx, ty)
    void calibrateAnchor(double wx, double wy, double targetTx, double targetTy) {
        bx = targetTx - ax * wx;
        by = targetTy - ay * wy;
    }

    void resetDefault() {
        ax = 3.0496009474e-05;
        bx = 0.61589673;
        ay = -3.0489054678e-05;
        by = 0.52436612;
    }
};

inline double distanceMeters(double wx1, double wy1, double wx2, double wy2) {
    return std::hypot(wx2 - wx1, wy2 - wy1);
}

// Convert GTA VI entity/camera heading (radians, 0 = North/+Y, CCW positive)
// into screen clockwise rotation in radians (0 = Up/North, CW positive).
inline float gtaHeadingToScreenCwRad(float rawHeading) {
    constexpr float kPi = 3.14159265358979323846f;
    float rad = rawHeading;
    if (std::fabs(rad) > 6.5f) {
        // Defensive fallback if a build ever returns degrees
        rad = rad * (kPi / 180.0f);
    }
    return -rad;
}

}  // namespace lmap
