#include "native_map_cam.h"
#include "vicehook_dyn.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace lmap {

namespace {

constexpr uint32_t  kExpectedBuildTs         = 1794606036u;
constexpr uintptr_t kRvaMapMgr               = 0x074FC260ull;
constexpr uintptr_t kRvaEventHub             = 0x07F00518ull;
constexpr uintptr_t kRvaNormToWorldFn        = 0x022DA8C0ull;
constexpr uint32_t  kMapCamChannelId         = 0x23u;
constexpr uintptr_t kMapCamListenerOffset    = 0x2B0ull;
constexpr uintptr_t kMapCamVpCtxOffset       = 0x1C0ull;
constexpr uintptr_t kMapCamHeadingOffset     = 0x238ull;
constexpr uintptr_t kMapCamCenterOffset      = 0x300ull;
constexpr uintptr_t kMapCamZoomOffset        = 0x314ull;
constexpr uintptr_t kMapCamInteriorOffset    = 0x3CCull;
constexpr uintptr_t kMapCamOpeningOffset     = 0x450ull;
constexpr uintptr_t kMapMgrOpenFlagOffset    = 0x40Dull;
constexpr uintptr_t kVpCtxSizeOffset         = 0x19A44ull;
constexpr uintptr_t kVpCtxGrcViewportOffset  = 0x1A4E0ull;
constexpr uintptr_t kVpCtxValidFlagOffset    = 0x1ABF4ull;

inline bool ptrOk(uint64_t p) {
    return p >= 0x10000ull && (p >> 47) == 0 && (p & 3ull) == 0;
}

struct RawMapCapture {
    bool mapMgrOpen;
    bool foundCam;
    bool inInterior;
    bool openingAnim;
    float vpW;
    float vpH;
    float zPlane;
    float camCenterX;
    float camCenterY;
    float camZoom;
    float camHeadingDeg;
    uint64_t mapMgrPtr;
    uint64_t mapCamPtr;
    uint64_t vpCtxPtr;
    float m00[16];
    float m40[16];
    float m80[16];
    float m200[16];
};

bool probeBuildPrologueSeh(uintptr_t base, size_t* outImageSize) {
    __try {
        auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
        auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
        size_t imgSz = nt->OptionalHeader.SizeOfImage;
        if (outImageSize) *outImageSize = imgSz;
        if (kRvaEventHub + 8 > imgSz || kRvaMapMgr + 8 > imgSz || kRvaNormToWorldFn + 8 > imgSz) {
            return false;
        }
        const uint8_t expected[8] = {0x56, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x89, 0xCE};
        const auto* p = reinterpret_cast<const uint8_t*>(base + kRvaNormToWorldFn);
        return std::memcmp(p, expected, 8) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool readLiveMapCamSeh(uintptr_t base, RawMapCapture* out) {
    std::memset(out, 0, sizeof(*out));
    __try {
        uint64_t mapMgr = *reinterpret_cast<const uint64_t*>(base + kRvaMapMgr);
        out->mapMgrPtr = mapMgr;
        if (!ptrOk(mapMgr)) return false;

        uint8_t openByte = *reinterpret_cast<const uint8_t*>(mapMgr + kMapMgrOpenFlagOffset);
        out->mapMgrOpen = (openByte == 1);
        if (!out->mapMgrOpen) return true;

        uint64_t hub = *reinterpret_cast<const uint64_t*>(base + kRvaEventHub);
        if (!ptrOk(hub)) return true;

        uint32_t bucketCount = *reinterpret_cast<const uint32_t*>(hub + 0x28);
        uint64_t buckets = *reinterpret_cast<const uint64_t*>(hub + 0x20);
        if (bucketCount == 0 || bucketCount > 65536 || !ptrOk(buckets)) return true;

        uint32_t bIdx = kMapCamChannelId % bucketCount;
        uint64_t entry = *reinterpret_cast<const uint64_t*>(buckets + static_cast<uintptr_t>(bIdx) * 8ull);
        uint64_t listHead = 0;
        for (int hops = 0; hops < 32 && ptrOk(entry); ++hops) {
            if (*reinterpret_cast<const uint32_t*>(entry) == kMapCamChannelId) {
                listHead = *reinterpret_cast<const uint64_t*>(entry + 0x08);
                break;
            }
            entry = *reinterpret_cast<const uint64_t*>(entry + 0x28);
        }
        if (!ptrOk(listHead)) return true;

        uint64_t cur = listHead;
        for (int nodes = 0; nodes < 16 && ptrOk(cur); ++nodes) {
            uint64_t candCam = cur - kMapCamListenerOffset;
            if (ptrOk(candCam) && (candCam & 0x0Full) == 0) {
                uint64_t vtbl = *reinterpret_cast<const uint64_t*>(candCam);
                uint32_t wflags = *reinterpret_cast<const uint32_t*>(candCam + 0x148);
                uint8_t vis1 = *reinterpret_cast<const uint8_t*>(candCam + 0x153);
                uint8_t vis2 = *reinterpret_cast<const uint8_t*>(candCam + 0x155);
                uint64_t vpCtx = *reinterpret_cast<const uint64_t*>(candCam + kMapCamVpCtxOffset);

                if (ptrOk(vtbl) && (wflags & 0x400u) == 0 && vis1 == 1 && vis2 == 1 && ptrOk(vpCtx)) {
                    uint8_t vpValid = *reinterpret_cast<const uint8_t*>(vpCtx + kVpCtxValidFlagOffset);
                    float vpW = *reinterpret_cast<const float*>(vpCtx + kVpCtxSizeOffset);
                    float vpH = *reinterpret_cast<const float*>(vpCtx + kVpCtxSizeOffset + 4);
                    if (vpValid == 1 && vpW >= 100.0f && vpW <= 16384.0f && vpH >= 100.0f && vpH <= 16384.0f) {
                        const uintptr_t vp = static_cast<uintptr_t>(vpCtx + kVpCtxGrcViewportOffset);

                        // Lock-free double-read consistency check (prevents half-updated matrices/zPlane mid-pan)
                        float a00[16], a40[16], a80[16], a200[16], aCenter[3];
                        float b00[16], b40[16], b80[16], b200[16], bCenter[3];
                        bool consistent = false;
                        for (int attempt = 0; attempt < 8; ++attempt) {
                            std::memcpy(a00,  reinterpret_cast<const void*>(vp + 0x000), 64);
                            std::memcpy(a40,  reinterpret_cast<const void*>(vp + 0x040), 64);
                            std::memcpy(a80,  reinterpret_cast<const void*>(vp + 0x080), 64);
                            std::memcpy(a200, reinterpret_cast<const void*>(vp + 0x200), 64);
                            std::memcpy(aCenter, reinterpret_cast<const void*>(candCam + kMapCamCenterOffset), 12);
                            MemoryBarrier();
                            std::memcpy(b00,  reinterpret_cast<const void*>(vp + 0x000), 64);
                            std::memcpy(b40,  reinterpret_cast<const void*>(vp + 0x040), 64);
                            std::memcpy(b80,  reinterpret_cast<const void*>(vp + 0x080), 64);
                            std::memcpy(b200, reinterpret_cast<const void*>(vp + 0x200), 64);
                            std::memcpy(bCenter, reinterpret_cast<const void*>(candCam + kMapCamCenterOffset), 12);
                            if (std::memcmp(a00, b00, 64) == 0 && std::memcmp(a40, b40, 64) == 0 &&
                                std::memcmp(a80, b80, 64) == 0 && std::memcmp(a200, b200, 64) == 0 &&
                                std::memcmp(aCenter, bCenter, 12) == 0) {
                                consistent = true;
                                break;
                            }
                            YieldProcessor();
                        }

                        out->foundCam = true;
                        out->mapCamPtr = candCam;
                        out->vpCtxPtr = vpCtx;
                        out->vpW = vpW;
                        out->vpH = vpH;
                        const float* ctr = consistent ? bCenter : aCenter;
                        out->camCenterX = ctr[0];
                        out->camCenterY = ctr[1];
                        out->zPlane = ctr[2];
                        out->camZoom = *reinterpret_cast<const float*>(candCam + kMapCamZoomOffset);
                        out->camHeadingDeg = *reinterpret_cast<const float*>(candCam + kMapCamHeadingOffset);
                        out->inInterior = (*reinterpret_cast<const uint8_t*>(candCam + kMapCamInteriorOffset) != 0);
                        out->openingAnim = (*reinterpret_cast<const uint32_t*>(candCam + kMapCamOpeningOffset) != 0);

                        std::memcpy(out->m00,  consistent ? b00  : a00,  64);
                        std::memcpy(out->m40,  consistent ? b40  : a40,  64);
                        std::memcpy(out->m80,  consistent ? b80  : a80,  64);
                        std::memcpy(out->m200, consistent ? b200 : a200, 64);
                        return true;
                    }
                }
            }
            cur = *reinterpret_cast<const uint64_t*>(cur + 0x10);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

NativeMapSnapshot lerpSnapshot(const NativeMapSnapshot& a, const NativeMapSnapshot& b, float t) {
    NativeMapSnapshot r = b;
    r.zPlane = a.zPlane + (b.zPlane - a.zPlane) * t;
    r.camCenterX = a.camCenterX + (b.camCenterX - a.camCenterX) * t;
    r.camCenterY = a.camCenterY + (b.camCenterY - a.camCenterY) * t;
    r.camZoom = a.camZoom + (b.camZoom - a.camZoom) * t;
    r.fullComposite = Mat4Col::lerp(a.fullComposite, b.fullComposite, t);
    return r;
}

}  // namespace

void CameraSyncBuffer::push(double timeSec, const NativeMapSnapshot& snap) {
    if (!snap.active) {
        clear();
        return;
    }
    if (m_samples.empty()) {
        m_samples.push_back({timeSec, snap});
        m_lastSeenSameSec = timeSec;
        return;
    }

    const auto& last = m_samples.back();
    if (last.snap.fullComposite.equals(snap.fullComposite) &&
        last.snap.zPlane == snap.zPlane) {
        // Matrix unchanged (same game frame): never push duplicates during panning,
        // which would cause flat-then-jump staircase velocity artifacts.
        m_lastSeenSameSec = timeSec;
        return;
    }

    // Matrix changed to a new game frame!
    double gap = timeSec - last.timeSec;
    if (gap > 0.065) {
        // Camera was stationary before this motion started: insert an anchor right before motion
        // began so interpolation moves smoothly without crawling across the idle gap.
        double anchorT = std::max(last.timeSec, m_lastSeenSameSec);
        if (timeSec - anchorT > 0.045) {
            anchorT = timeSec - std::clamp(m_estGameFrameSec, 0.010, 0.035);
        }
        if (anchorT > last.timeSec + 1e-4 && anchorT < timeSec - 1e-4) {
            m_samples.push_back({anchorT, last.snap});
        }
    } else if (gap >= 0.004 && gap <= 0.065) {
        m_estGameFrameSec = m_estGameFrameSec * 0.8 + gap * 0.2;
    }

    m_samples.push_back({timeSec, snap});
    m_lastSeenSameSec = timeSec;
    while (m_samples.size() > kMaxSamples) {
        m_samples.pop_front();
    }
}

bool CameraSyncBuffer::sample(double nowSec, int delayMs, NativeMapSnapshot& out) const {
    if (m_samples.empty()) return false;
    if (delayMs == 0 || m_samples.size() == 1) {
        out = m_samples.back().snap;
        return true;
    }

    double targetT = nowSec - (static_cast<double>(delayMs) * 0.001);

    // Delay compensation (positive delayMs -> sample past matrix matching game D3D12 swapchain latency)
    if (delayMs > 0) {
        if (targetT <= m_samples.front().timeSec) {
            out = m_samples.front().snap;
            return true;
        }
        if (targetT >= m_samples.back().timeSec) {
            out = m_samples.back().snap;
            return true;
        }
        for (size_t i = m_samples.size() - 1; i > 0; --i) {
            const auto& prev = m_samples[i - 1];
            const auto& next = m_samples[i];
            if (targetT >= prev.timeSec && targetT <= next.timeSec) {
                double span = next.timeSec - prev.timeSec;
                float alpha = (span > 1e-6) ? static_cast<float>((targetT - prev.timeSec) / span) : 1.0f;
                out = lerpSnapshot(prev.snap, next.snap, std::clamp(alpha, 0.0f, 1.0f));
                return true;
            }
        }
        out = m_samples.back().snap;
        return true;
    }

    // Negative delayMs -> forward extrapolation (with smooth stop-decay to prevent overshoot)
    const auto& last = m_samples.back();
    const auto& prev = m_samples[m_samples.size() - 2];
    if (prev.snap.fullComposite.equals(last.snap.fullComposite)) {
        out = last.snap;
        return true;
    }
    double dt = last.timeSec - prev.timeSec;
    double age = std::max(0.0, nowSec - last.timeSec);
    if (dt < 0.003 || dt > 0.12 || age > dt * 2.6) {
        out = last.snap;
        return true;
    }
    // Smoothly decay extrapolation toward 0 once age exceeds 1.2 game frames (camera stopping)
    double decay = 1.0;
    if (age > dt * 1.2) {
        decay = std::clamp(1.0 - (age - dt * 1.2) / (dt * 1.4), 0.0, 1.0);
    }
    double leadSec = std::clamp(targetT - last.timeSec, 0.0, 0.060) * decay;
    float t = 1.0f + static_cast<float>(leadSec / dt);
    out = lerpSnapshot(prev.snap, last.snap, std::clamp(t, 1.0f, 3.0f));
    return true;
}

Mat4Col NativeMapCamReader::computeFullComposite(const Mat4Col& m00, const Mat4Col& m40,
                                                 const Mat4Col& m80, const Mat4Col& m200) {
    Mat4Col a = Mat4Col::mul(m80, m40);
    Mat4Col b = Mat4Col::mul(a, m00);
    return Mat4Col::mul(m200, b);
}

void NativeMapCamReader::init(void* gameBase, uint32_t gameVersion) {
    m_base = reinterpret_cast<uintptr_t>(gameBase);
    m_verified = false;
    m_loggedFirstOpen = false;
    m_syncBuf.clear();
    if (!m_base) {
        vh::log("NativeMapCam: getGameBase() returned null");
        return;
    }
    if (gameVersion != 0 && gameVersion != kExpectedBuildTs) {
        vh::log("NativeMapCam: unexpected build %u (expected %u); probing prologue anyway",
                gameVersion, kExpectedBuildTs);
    }
    m_verified = probeBuildPrologueSeh(m_base, &m_imageSize);
    vh::log("NativeMapCam: base=0x%llX size=0x%zX verified=%d (read-only, tear-free, latency-synced)",
            static_cast<unsigned long long>(m_base), m_imageSize, m_verified ? 1 : 0);
}

bool NativeMapCamReader::poll(NativeMapSnapshot& out) {
    out = NativeMapSnapshot{};
    out.supportedBuild = m_verified;
    if (!m_verified || !m_base) return false;

    RawMapCapture raw{};
    if (!readLiveMapCamSeh(m_base, &raw)) return false;

    out.mapMgrOpen = raw.mapMgrOpen;
    if (!raw.foundCam) return true;

    Mat4Col m00{}, m40{}, m80{}, m200{};
    std::memcpy(m00.c, raw.m00, 64);
    std::memcpy(m40.c, raw.m40, 64);
    std::memcpy(m80.c, raw.m80, 64);
    std::memcpy(m200.c, raw.m200, 64);

    out.vpW = raw.vpW;
    out.vpH = raw.vpH;
    out.zPlane = std::isfinite(raw.zPlane) ? raw.zPlane : 0.0f;
    out.camCenterX = std::isfinite(raw.camCenterX) ? raw.camCenterX : 0.0f;
    out.camCenterY = std::isfinite(raw.camCenterY) ? raw.camCenterY : 0.0f;
    out.camZoom = (std::isfinite(raw.camZoom) && raw.camZoom > 0.0f) ? raw.camZoom : 1.0f;
    out.camHeadingDeg = std::isfinite(raw.camHeadingDeg) ? raw.camHeadingDeg : 0.0f;
    out.inInterior = raw.inInterior;
    out.openingAnim = raw.openingAnim;
    out.fullComposite = computeFullComposite(m00, m40, m80, m200);
    out.active = true;

    if (!m_loggedFirstOpen) {
        m_loggedFirstOpen = true;
        float cnx = 0.0f, cny = 0.0f;
        bool projOk = out.projectWorldToNorm(out.camCenterX, out.camCenterY, out.zPlane, cnx, cny);
        vh::log("NativeMapCam OPEN: mapMgr=0x%llX mapCam=0x%llX vpCtx=0x%llX vp=%.0fx%.0f center=(%.1f,%.1f,z=%.1f) zoom=%.3f projCenter=(%.3f,%.3f) ok=%d",
                static_cast<unsigned long long>(raw.mapMgrPtr),
                static_cast<unsigned long long>(raw.mapCamPtr),
                static_cast<unsigned long long>(raw.vpCtxPtr),
                out.vpW, out.vpH, out.camCenterX, out.camCenterY, out.zPlane, out.camZoom,
                cnx, cny, projOk ? 1 : 0);
    }
    return true;
}

bool NativeMapCamReader::pollSynced(double nowSec, int syncDelayMs, NativeMapSnapshot& out) {
    NativeMapSnapshot fresh{};
    if (!poll(fresh)) {
        m_syncBuf.clear();
        out = fresh;
        return false;
    }
    if (!fresh.active) {
        m_syncBuf.clear();
        out = fresh;
        return true;
    }
    m_syncBuf.push(nowSec, fresh);
    if (!m_syncBuf.sample(nowSec, syncDelayMs, out)) {
        out = fresh;
    }
    return true;
}

}  // namespace lmap
