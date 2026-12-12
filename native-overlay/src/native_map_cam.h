#pragma once
#include <cmath>
#include <cstdint>
#include <deque>

namespace lmap {

struct Mat4Col {
    // 4 columns of 4 floats (column-major, matching RAGE grcViewport SIMD layout)
    float c[4][4] = {};

    static Mat4Col mul(const Mat4Col& a, const Mat4Col& b) {
        Mat4Col r{};
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                r.c[col][row] = a.c[0][row] * b.c[col][0] +
                                a.c[1][row] * b.c[col][1] +
                                a.c[2][row] * b.c[col][2] +
                                a.c[3][row] * b.c[col][3];
            }
        }
        return r;
    }

    static Mat4Col lerp(const Mat4Col& a, const Mat4Col& b, float t) {
        Mat4Col r{};
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                r.c[col][row] = a.c[col][row] + (b.c[col][row] - a.c[col][row]) * t;
            }
        }
        return r;
    }

    bool equals(const Mat4Col& o) const {
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                if (c[col][row] != o.c[col][row]) return false;
            }
        }
        return true;
    }
};

struct NativeMapSnapshot {
    bool supportedBuild = false;
    bool mapMgrOpen = false;
    bool active = false;
    bool inInterior = false;
    bool openingAnim = false;

    float vpW = 1920.0f;
    float vpH = 1080.0f;
    float zPlane = 0.0f;
    float camCenterX = 0.0f;
    float camCenterY = 0.0f;
    float camZoom = 1.0f;
    float camHeadingDeg = 0.0f;

    Mat4Col fullComposite{};

    bool projectWorldToNorm(double wx, double wy, double wz, float& outNx, float& outNy) const {
        if (!active || vpW <= 1.0f || vpH <= 1.0f) return false;
        const float x = static_cast<float>(wx);
        const float y = static_cast<float>(wy);
        const float z = static_cast<float>(wz);

        const float cx = fullComposite.c[0][0] * x + fullComposite.c[1][0] * y +
                         fullComposite.c[2][0] * z + fullComposite.c[3][0];
        const float cy = fullComposite.c[0][1] * x + fullComposite.c[1][1] * y +
                         fullComposite.c[2][1] * z + fullComposite.c[3][1];
        const float cw = fullComposite.c[0][3] * x + fullComposite.c[1][3] * y +
                         fullComposite.c[2][3] * z + fullComposite.c[3][3];

        if (!std::isfinite(cw) || cw <= 1e-4f) return false;
        const float invW = 1.0f / cw;
        outNx = (cx * invW) / vpW;
        outNy = (cy * invW) / vpH;
        return std::isfinite(outNx) && std::isfinite(outNy);
    }

    void normToDip(float nx, float ny, float viewW, float viewH, float& sx, float& sy) const {
        sx = nx * viewW;
        sy = ny * viewH;
    }

    bool projectWorldToDip(double wx, double wy, float viewW, float viewH, float& sx, float& sy) const {
        float nx = 0.0f, ny = 0.0f;
        if (!projectWorldToNorm(wx, wy, static_cast<double>(zPlane), nx, ny)) return false;
        normToDip(nx, ny, viewW, viewH, sx, sy);
        return true;
    }
};

// Timestamped keyframe ring buffer that aligns overlay matrix presentation with the game's D3D12/DXGI render latency
class CameraSyncBuffer {
public:
    void clear() {
        m_samples.clear();
        m_lastSeenSameSec = 0.0;
        m_estGameFrameSec = 0.020;
    }

    void push(double timeSec, const NativeMapSnapshot& snap);

    // Sample interpolated (or smoothly extrapolated if delayMs < 0) snapshot at (nowSec - delayMs/1000.0)
    bool sample(double nowSec, int delayMs, NativeMapSnapshot& out) const;

    size_t size() const { return m_samples.size(); }

private:
    struct Entry {
        double timeSec = 0.0;
        NativeMapSnapshot snap;
    };
    static constexpr size_t kMaxSamples = 96;
    std::deque<Entry> m_samples;
    double m_lastSeenSameSec = 0.0;
    double m_estGameFrameSec = 0.020;
};

class NativeMapCamReader {
public:
    void init(void* gameBase, uint32_t gameVersion);
    bool poll(NativeMapSnapshot& out);

    // Poll with tear-free read + latency-compensated interpolation
    bool pollSynced(double nowSec, int syncDelayMs, NativeMapSnapshot& out);

    static Mat4Col computeFullComposite(const Mat4Col& m00, const Mat4Col& m40,
                                        const Mat4Col& m80, const Mat4Col& m200);

private:
    uintptr_t m_base = 0;
    size_t m_imageSize = 0;
    bool m_verified = false;
    bool m_loggedFirstOpen = false;
    CameraSyncBuffer m_syncBuf;
};

}  // namespace lmap
