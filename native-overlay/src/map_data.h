#pragma once
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "config.h"

namespace lmap {

struct IconRect {
    int x = 0, y = 0, w = 0, h = 0;
    bool valid() const { return w > 0 && h > 0; }
};

struct Category {
    int id = 0;
    int groupIndex = 0;
    MapSource source = MapSource::Gamersky;
    std::string name;
    std::wstring wname;
    uint32_t rgb = 0x38E8FF;
    IconRect iconRect;
    bool enabled = false;
    int totalCount = 0;
    int collectedCount = 0;
};

struct CategoryGroup {
    int id = 0;
    MapSource source = MapSource::Gamersky;
    std::string name;
    std::wstring wname;
    uint32_t rgb = 0x38E8FF;
    bool expanded = false;
    std::vector<int> categoryIndices;  // indices into Dataset::categories
};

struct RegionLabel {
    std::string name;
    std::wstring wname;
    double tx = 0.0;
    double ty = 0.0;
};

struct Marker {
    int64_t id = 0;
    MapSource source = MapSource::Gamersky;
    int catId = 0;
    int catIndex = -1;     // index into Dataset::categories
    std::string progressKey;
    std::string title;
    std::wstring wtitle;
    std::string titleLower;
    std::string desc;
    std::wstring wdesc;
    double tx = 0.0;       // normalized [0,1] in z=8 tile (127,127)
    double ty = 0.0;
    double wx = 0.0;       // calibrated GTA VI world coords
    double wy = 0.0;
};

struct Dataset {
    static constexpr int kGridN = 64;
    MapSource source = MapSource::Gamersky;
    bool loaded = false;
    std::vector<CategoryGroup> groups;
    std::vector<Category> categories;
    std::unordered_map<int, int> catIdToIndex;
    std::vector<RegionLabel> regions;
    std::vector<Marker> markers;
    std::vector<int> grid[kGridN * kGridN];

    bool loadFromJson(const std::filesystem::path& path, MapSource src, const ProgressStore& progress);
    void applyPresetCoreCollectibles();
    void setAllCategories(bool enabled);
    void toggleGroup(int groupIdx);
    void recountCollected(const ProgressStore& progress);
    void queryRect(double minTx, double minTy, double maxTx, double maxTy, std::vector<int>& outIndices) const;
};

struct MarkerRef {
    MapSource source = MapSource::Gamersky;
    int index = -1;
    bool valid() const { return index >= 0; }
    bool operator==(const MarkerRef& o) const { return source == o.source && index == o.index; }
    bool operator!=(const MarkerRef& o) const { return !(*this == o); }
};

class MapDataStore {
public:
    Dataset gamersky;
    Dataset mapgenie;
    ProgressStore progress;
    std::filesystem::path progressPath;

    bool loadAll(const std::filesystem::path& baseDir);
    void saveFilters();
    bool toggleCollected(const MarkerRef& ref);
    bool isCollected(const MarkerRef& ref) const;

    const Dataset& datasetFor(MapSource src) const {
        return src == MapSource::MapGenie ? mapgenie : gamersky;
    }
    Dataset& datasetFor(MapSource src) {
        return src == MapSource::MapGenie ? mapgenie : gamersky;
    }

    const Marker* getMarker(const MarkerRef& ref) const;
    const Category* getCategory(const MarkerRef& ref) const;

    void search(MapSource activeSource, const std::string& utf8Query,
                double playerWx, double playerWy, bool hideCollected,
                std::vector<MarkerRef>& outResults, size_t maxResults = 120) const;

    void totalsFor(MapSource activeSource, int& outCollected, int& outTotal) const;

    static std::wstring utf8ToWide(const std::string& s);
    static std::string wideToUtf8(const std::wstring& w);
    static std::string toLowerAscii(const std::string& s);

private:
    mutable std::mutex m_saveMtx;
    std::filesystem::path m_filtersPath;
    std::unordered_set<int> m_gamerskyFilters;
    std::unordered_set<int> m_mapgenieFilters;
    bool m_gamerskyFiltersKnown = false;
    bool m_mapgenieFiltersKnown = false;
    void loadFilters();
};

}  // namespace lmap
