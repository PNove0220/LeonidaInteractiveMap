#pragma once
#include <windows.h>
#include <d2d1_1.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <filesystem>

namespace lmap {

// Lightweight WIC icon atlas loader for Gamersky (ZH) & MapGenie (EN) markers
class IconAtlasManager {
public:
    IconAtlasManager() = default;
    ~IconAtlasManager() { shutdown(); }

    bool init(const std::filesystem::path& baseDir, ID2D1DeviceContext* dc);
    void shutdown();

    ID2D1Bitmap* gamerskyAtlas() const { return m_gsAtlas.Get(); }
    ID2D1Bitmap* mapgenieAtlas() const { return m_mgAtlas.Get(); }

private:
    Microsoft::WRL::ComPtr<ID2D1Bitmap> loadBitmapFromFile(ID2D1DeviceContext* dc, const std::filesystem::path& path);

    Microsoft::WRL::ComPtr<IWICImagingFactory> m_wic;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_gsAtlas;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_mgAtlas;
};

}  // namespace lmap
