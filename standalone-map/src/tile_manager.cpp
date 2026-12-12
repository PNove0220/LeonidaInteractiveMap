#include "tile_manager.h"
#include "vicehook_dyn.h"
#include <winhttp.h>
#include <algorithm>
#include <fstream>

namespace lmap {

bool TileManager::init(const std::filesystem::path& baseDir, ID2D1DeviceContext* dc, bool enableOnline) {
    shutdown();
    m_baseDir = baseDir;
    m_onlineEnabled.store(enableOnline, std::memory_order_relaxed);
    m_stop.store(false, std::memory_order_relaxed);

    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&m_wic));
    if (FAILED(hr)) {
        vh::log("WIC factory creation failed: 0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    m_dayBase   = loadBitmapFromFile(dc, baseDir / "tiles" / "day_base.jpg");
    m_nightBase = loadBitmapFromFile(dc, baseDir / "tiles" / "night_base.jpg");
    m_gsAtlas   = loadBitmapFromFile(dc, baseDir / "icons" / "gamersky_atlas.png");
    m_mgAtlas   = loadBitmapFromFile(dc, baseDir / "icons" / "mapgenie_atlas.png");

    vh::log("TileManager assets: day=%d night=%d gsAtlas=%d mgAtlas=%d",
            m_dayBase ? 1 : 0, m_nightBase ? 1 : 0, m_gsAtlas ? 1 : 0, m_mgAtlas ? 1 : 0);

    // Start 2 background WinHTTP / disk tile workers
    for (int i = 0; i < 2; ++i) {
        m_workers.emplace_back([this]() { workerLoop(); });
    }
    return (m_dayBase || m_nightBase);
}

void TileManager::shutdown() {
    m_stop.store(true, std::memory_order_relaxed);
    m_queueCv.notify_all();
    for (auto& t : m_workers) {
        if (t.joinable()) t.join();
    }
    m_workers.clear();
    {
        std::lock_guard<std::mutex> lk(m_queueMtx);
        m_requestQueue.clear();
        m_inFlight.clear();
        m_readyQueue.clear();
    }
    m_cache.clear();
    m_failed.clear();
    m_dayBase.Reset();
    m_nightBase.Reset();
    m_gsAtlas.Reset();
    m_mgAtlas.Reset();
    m_wic.Reset();
}

Microsoft::WRL::ComPtr<ID2D1Bitmap> TileManager::loadBitmapFromFile(ID2D1DeviceContext* dc, const std::filesystem::path& path) {
    if (!m_wic || !dc || !std::filesystem::exists(path)) return nullptr;
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(m_wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                WICDecodeMetadataCacheOnLoad, &decoder))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return nullptr;
    Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
    if (FAILED(m_wic->CreateFormatConverter(&conv))) return nullptr;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(dc->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &bmp))) return nullptr;
    return bmp;
}

Microsoft::WRL::ComPtr<ID2D1Bitmap> TileManager::loadBitmapFromBytes(ID2D1DeviceContext* dc, const uint8_t* data, size_t size) {
    if (!m_wic || !dc || !data || size == 0) return nullptr;
    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(m_wic->CreateStream(&stream))) return nullptr;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size)))) return nullptr;
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(m_wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return nullptr;
    Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
    if (FAILED(m_wic->CreateFormatConverter(&conv))) return nullptr;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(dc->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &bmp))) return nullptr;
    return bmp;
}

std::filesystem::path TileManager::cachePathFor(const TileKey& key) const {
    const char* tdir = (key.theme == 1) ? "day" : "night";
    char name[64];
    std::snprintf(name, sizeof(name), "%d_%d.jpg", key.x, key.y);
    return m_baseDir / "tiles" / "cache" / tdir / std::to_string(key.z) / name;
}

ID2D1Bitmap* TileManager::getOrRequestTile(MapTheme theme, int z, int x, int y) {
    TileKey key{theme == MapTheme::Day ? 1 : 0, z, x, y};
    auto it = m_cache.find(key);
    if (it != m_cache.end()) {
        it->second.lastUsedFrame = m_frame;
        return it->second.bmp.Get();
    }
    if (m_failed.find(key) != m_failed.end()) return nullptr;

    {
        std::lock_guard<std::mutex> lk(m_queueMtx);
        if (m_inFlight.find(key) != m_inFlight.end()) return nullptr;
        // Bound queue size so fast panning prioritizes current view
        if (m_requestQueue.size() >= 48) {
            TileKey old = m_requestQueue.front();
            m_requestQueue.pop_front();
            m_inFlight.erase(old);
        }
        m_inFlight.insert(key);
        m_requestQueue.push_back(key);
    }
    m_queueCv.notify_one();
    return nullptr;
}

void TileManager::pumpUploads(ID2D1DeviceContext* dc, int maxPerFrame) {
    ++m_frame;
    if (!dc) return;

    for (int i = 0; i < maxPerFrame; ++i) {
        DecodedReady item;
        {
            std::lock_guard<std::mutex> lk(m_queueMtx);
            if (m_readyQueue.empty()) break;
            item = std::move(m_readyQueue.front());
            m_readyQueue.pop_front();
        }
        if (item.bytes.empty()) {
            m_failed.insert(item.key);
            continue;
        }
        auto bmp = loadBitmapFromBytes(dc, item.bytes.data(), item.bytes.size());
        if (bmp) {
            m_cache[item.key] = CachedTile{std::move(bmp), m_frame};
            evictIfNeeded();
        } else {
            m_failed.insert(item.key);
        }
    }
}

void TileManager::evictIfNeeded() {
    while (m_cache.size() > kMaxCachedTiles) {
        auto oldest = m_cache.begin();
        for (auto it = m_cache.begin(); it != m_cache.end(); ++it) {
            if (it->second.lastUsedFrame < oldest->second.lastUsedFrame) oldest = it;
        }
        m_cache.erase(oldest);
    }
}

void TileManager::workerLoop() {
    while (!m_stop.load(std::memory_order_relaxed)) {
        TileKey key;
        {
            std::unique_lock<std::mutex> lk(m_queueMtx);
            m_queueCv.wait(lk, [this]() {
                return m_stop.load(std::memory_order_relaxed) || !m_requestQueue.empty();
            });
            if (m_stop.load(std::memory_order_relaxed)) break;
            // LIFO: newest requested tiles (current viewport) get loaded first
            key = m_requestQueue.back();
            m_requestQueue.pop_back();
        }

        std::vector<uint8_t> bytes;
        auto cp = cachePathFor(key);
        if (std::filesystem::exists(cp)) {
            std::ifstream f(cp, std::ios::binary | std::ios::ate);
            if (f.is_open()) {
                auto sz = f.tellg();
                if (sz > 0 && sz < 4 * 1024 * 1024) {
                    bytes.resize(static_cast<size_t>(sz));
                    f.seekg(0);
                    f.read(reinterpret_cast<char*>(bytes.data()), sz);
                }
            }
        } else if (m_onlineEnabled.load(std::memory_order_relaxed)) {
            if (downloadTile(key, bytes) && !bytes.empty()) {
                std::error_code ec;
                std::filesystem::create_directories(cp.parent_path(), ec);
                std::ofstream out(cp, std::ios::binary);
                if (out.is_open()) {
                    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                }
            }
        }

        {
            std::lock_guard<std::mutex> lk(m_queueMtx);
            m_inFlight.erase(key);
            if (!m_stop.load(std::memory_order_relaxed)) {
                m_readyQueue.push_back(DecodedReady{key, std::move(bytes)});
            }
        }
    }
}

bool TileManager::downloadTile(const TileKey& key, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    auto fetchOne = [&](const wchar_t* host, const std::wstring& path, const wchar_t* extraHeader) -> bool {
        HINTERNET hSession = WinHttpOpen(L"LeonidaMapOverlay/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                         WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession) return false;
        WinHttpSetTimeouts(hSession, 4000, 4000, 5000, 8000);
        HINTERNET hConnect = WinHttpConnect(hSession, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!hConnect) { WinHttpCloseHandle(hSession); return false; }

        HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        bool ok = false;
        if (hReq) {
            if (extraHeader) {
                WinHttpAddRequestHeaders(hReq, extraHeader, static_cast<DWORD>(-1L), WINHTTP_ADDREQ_FLAG_ADD);
            }
            if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hReq, nullptr)) {
                DWORD status = 0, stSz = sizeof(status);
                WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &stSz, WINHTTP_NO_HEADER_INDEX);
                if (status == 200) {
                    DWORD avail = 0;
                    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                        size_t oldSz = outBytes.size();
                        if (oldSz + avail > 4 * 1024 * 1024) break;
                        outBytes.resize(oldSz + avail);
                        DWORD read = 0;
                        if (!WinHttpReadData(hReq, outBytes.data() + oldSz, avail, &read)) break;
                        outBytes.resize(oldSz + read);
                    }
                    ok = !outBytes.empty();
                }
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return ok;
    };

    wchar_t pathBuf[256];
    if (key.theme == 1) {
        // Day tiles: MapGenie primary, Gamersky fallback (pixel-identical)
        std::swprintf(pathBuf, 256, L"/games/grand-theft-auto-6/leonida/day-v2/%d/%d/%d.jpg",
                      key.z, key.y, key.x);
        if (fetchOne(L"tiles.mapgenie.io", pathBuf, nullptr)) return true;
        outBytes.clear();
        std::swprintf(pathBuf, 256, L"/webimg13/db/game_map/gta6_new/%d/%d_%d.jpg",
                      key.z, key.x, key.y);
        return fetchOne(L"image.gamersky.com", pathBuf, L"Referer: https://www.gamersky.com/tools/map/gta6/\r\n");
    } else {
        std::swprintf(pathBuf, 256, L"/games/grand-theft-auto-6/leonida/night-v3/%d/%d/%d.jpg",
                      key.z, key.y, key.x);
        return fetchOne(L"tiles.mapgenie.io", pathBuf, nullptr);
    }
}

}  // namespace lmap
