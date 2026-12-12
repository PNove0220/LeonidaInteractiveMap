#pragma once
#include <windows.h>
#include <d2d1_1.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "config.h"

namespace lmap {

struct TileKey {
    int theme = 0;  // 0 = Night, 1 = Day
    int z = 12;
    int x = 0;
    int y = 0;
    bool operator==(const TileKey& o) const {
        return theme == o.theme && z == o.z && x == o.x && y == o.y;
    }
};

struct TileKeyHash {
    size_t operator()(const TileKey& k) const {
        uint64_t h = (static_cast<uint64_t>(k.theme) << 56) ^
                     (static_cast<uint64_t>(k.z) << 48) ^
                     (static_cast<uint64_t>(k.x) << 24) ^
                     static_cast<uint64_t>(k.y);
        h ^= (h >> 33);
        h *= 0xff51afd7ed558ccdULL;
        h ^= (h >> 33);
        return static_cast<size_t>(h);
    }
};

class TileManager {
public:
    TileManager() = default;
    ~TileManager() { shutdown(); }

    bool init(const std::filesystem::path& baseDir, ID2D1DeviceContext* dc, bool enableOnline);
    void setOnlineEnabled(bool enabled) { m_onlineEnabled.store(enabled, std::memory_order_relaxed); }
    void shutdown();

    // Must be called on the D2D render thread (decodes up to N ready tiles per frame)
    void pumpUploads(ID2D1DeviceContext* dc, int maxPerFrame = 4);

    // Static assets
    ID2D1Bitmap* baseMap(MapTheme theme) const {
        return theme == MapTheme::Day ? m_dayBase.Get() : m_nightBase.Get();
    }
    ID2D1Bitmap* gamerskyAtlas() const { return m_gsAtlas.Get(); }
    ID2D1Bitmap* mapgenieAtlas() const { return m_mgAtlas.Get(); }

    // Look up or asynchronously schedule a z=13..15 HD tile. Returns nullptr if not yet ready.
    ID2D1Bitmap* getOrRequestTile(MapTheme theme, int z, int x, int y);

private:
    struct CachedTile {
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
        uint64_t lastUsedFrame = 0;
    };
    struct DecodedReady {
        TileKey key;
        std::vector<uint8_t> bytes;
    };

    Microsoft::WRL::ComPtr<ID2D1Bitmap> loadBitmapFromFile(ID2D1DeviceContext* dc, const std::filesystem::path& path);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> loadBitmapFromBytes(ID2D1DeviceContext* dc, const uint8_t* data, size_t size);
    void workerLoop();
    bool downloadTile(const TileKey& key, std::vector<uint8_t>& outBytes);
    std::filesystem::path cachePathFor(const TileKey& key) const;
    void evictIfNeeded();

    std::filesystem::path m_baseDir;
    Microsoft::WRL::ComPtr<IWICImagingFactory> m_wic;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_dayBase;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_nightBase;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_gsAtlas;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_mgAtlas;

    std::unordered_map<TileKey, CachedTile, TileKeyHash> m_cache;
    std::unordered_set<TileKey, TileKeyHash> m_failed;
    uint64_t m_frame = 0;
    static constexpr size_t kMaxCachedTiles = 96;

    std::mutex m_queueMtx;
    std::condition_variable m_queueCv;
    std::deque<TileKey> m_requestQueue;
    std::unordered_set<TileKey, TileKeyHash> m_inFlight;
    std::deque<DecodedReady> m_readyQueue;

    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_onlineEnabled{true};
    std::vector<std::thread> m_workers;
};

}  // namespace lmap
