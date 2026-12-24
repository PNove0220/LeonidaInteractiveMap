#include "map_data.h"
#include "json_mini.h"
#include "vicehook_dyn.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace lmap {

std::wstring MapDataStore::utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring w(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), len);
    return w;
}

std::string MapDataStore::wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string s(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), len, nullptr, nullptr);
    return s;
}

std::string MapDataStore::toLowerAscii(const std::string& s) {
    std::string r = s;
    for (char& c : r) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return r;
}

namespace {
uint32_t parseHexRgb(const std::string& hex, uint32_t def = 0x38E8FF) {
    if (hex.empty()) return def;
    const char* p = hex.c_str();
    if (*p == '#') ++p;
    char* end = nullptr;
    unsigned long v = std::strtoul(p, &end, 16);
    if (end == p) return def;
    return static_cast<uint32_t>(v & 0xFFFFFFu);
}

bool containsAny(const std::string& hay, std::initializer_list<const char*> needles) {
    for (const char* n : needles) {
        if (hay.find(n) != std::string::npos) return true;
    }
    return false;
}
}  // namespace

bool Dataset::loadFromJson(const std::filesystem::path& path, MapSource src, const ProgressStore& progress) {
    source = src;
    loaded = false;
    groups.clear();
    categories.clear();
    catIdToIndex.clear();
    regions.clear();
    markers.clear();
    for (auto& cell : grid) cell.clear();

    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) {
        vh::log("Data file not found: %s", path.string().c_str());
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    Json root;
    if (!Json::parse(ss.str(), root) || !root.isObject()) {
        vh::log("Failed to parse JSON: %s", path.string().c_str());
        return false;
    }

    if (auto* jGroups = root.get("groups"); jGroups && jGroups->isArray()) {
        groups.reserve(jGroups->arr.size());
        for (const auto& jg : jGroups->arr) {
            CategoryGroup g;
            g.id = static_cast<int>(jg.getInt("id"));
            g.source = src;
            g.name = jg.getString("name");
            g.wname = MapDataStore::utf8ToWide(g.name);
            g.rgb = parseHexRgb(jg.getString("color"), 0x38E8FF);
            g.expanded = false;
            int gIdx = static_cast<int>(groups.size());

            if (auto* jCats = jg.get("categories"); jCats && jCats->isArray()) {
                for (const auto& jc : jCats->arr) {
                    Category c;
                    c.id = static_cast<int>(jc.getInt("id"));
                    c.groupIndex = gIdx;
                    c.source = src;
                    c.name = jc.getString("name");
                    c.wname = MapDataStore::utf8ToWide(c.name);
                    c.rgb = parseHexRgb(jc.getString("color"), g.rgb);
                    if (auto* r = jc.get("iconRect"); r && r->isArray() && r->arr.size() == 4) {
                        c.iconRect.x = static_cast<int>(r->arr[0].num);
                        c.iconRect.y = static_cast<int>(r->arr[1].num);
                        c.iconRect.w = static_cast<int>(r->arr[2].num);
                        c.iconRect.h = static_cast<int>(r->arr[3].num);
                    }
                    int cIdx = static_cast<int>(categories.size());
                    catIdToIndex[c.id] = cIdx;
                    g.categoryIndices.push_back(cIdx);
                    categories.push_back(std::move(c));
                }
            }
            groups.push_back(std::move(g));
        }
    }

    if (auto* jRegs = root.get("regions"); jRegs && jRegs->isArray()) {
        regions.reserve(jRegs->arr.size());
        for (const auto& jr : jRegs->arr) {
            RegionLabel r;
            r.name = jr.getString("name");
            if (r.name.empty()) continue;
            r.wname = MapDataStore::utf8ToWide(r.name);
            r.tx = jr.getNumber("tx");
            r.ty = jr.getNumber("ty");
            regions.push_back(std::move(r));
        }
    }

    const char* prefix = (src == MapSource::Gamersky) ? "gs:" : "mg:";
    if (auto* jMarkers = root.get("markers"); jMarkers && jMarkers->isArray()) {
        markers.reserve(jMarkers->arr.size());
        for (const auto& jm : jMarkers->arr) {
            Marker m;
            m.id = jm.getInt("id");
            m.source = src;
            m.catId = static_cast<int>(jm.getInt("catId"));
            auto it = catIdToIndex.find(m.catId);
            if (it != catIdToIndex.end()) {
                m.catIndex = it->second;
            }
            m.progressKey = std::string(prefix) + std::to_string(m.id);
            m.title = jm.getString("title");
            m.wtitle = MapDataStore::utf8ToWide(m.title);
            m.titleLower = MapDataStore::toLowerAscii(m.title);
            m.desc = jm.getString("desc");
            m.wdesc = MapDataStore::utf8ToWide(m.desc);
            m.tx = jm.getNumber("tx");
            m.ty = jm.getNumber("ty");
            m.wx = jm.getNumber("wx");
            m.wy = jm.getNumber("wy");

            int mIdx = static_cast<int>(markers.size());
            int gx = std::clamp(static_cast<int>(m.tx * kGridN), 0, kGridN - 1);
            int gy = std::clamp(static_cast<int>(m.ty * kGridN), 0, kGridN - 1);
            grid[gy * kGridN + gx].push_back(mIdx);

            if (m.catIndex >= 0) {
                categories[m.catIndex].totalCount++;
                if (progress.isCollected(m.progressKey)) {
                    categories[m.catIndex].collectedCount++;
                }
            }
            markers.push_back(std::move(m));
        }
    }

    applyPresetCoreCollectibles();
    loaded = true;
    vh::log("Loaded %s: %zu groups, %zu categories, %zu markers, %zu regions",
            src == MapSource::Gamersky ? "Gamersky(ZH)" : "MapGenie(EN)",
            groups.size(), categories.size(), markers.size(), regions.size());
    return true;
}

void Dataset::applyPresetCoreCollectibles() {
    for (auto& c : categories) c.enabled = false;
    for (auto& g : groups) g.expanded = false;

    if (source == MapSource::Gamersky) {
        // Enable high-value groups/categories: 重要 & 收藏
        for (size_t gi = 0; gi < groups.size(); ++gi) {
            auto& g = groups[gi];
            if (g.name.find("重要") != std::string::npos ||
                g.name.find("收藏") != std::string::npos) {
                g.expanded = (gi == 0);
                for (int ci : g.categoryIndices) {
                    const auto& nm = categories[ci].name;
                    // Keep core collectibles & key spots enabled by default without flooding map
                    if (containsAny(nm, {"藏身处", "随机事件", "彩蛋", "出众载具", "改款武器",
                                         "收藏卡", "雕塑", "壁画", "火烈鸟", "达布隆", "冥想",
                                         "广告牌", "水下发现", "杂志", "Ahol", "街头艺术", "独特歌单"})) {
                        categories[ci].enabled = true;
                    }
                }
            }
        }
    } else {
        // MapGenie core collectibles + safehouses + standout vehicles
        for (size_t gi = 0; gi < groups.size(); ++gi) {
            auto& g = groups[gi];
            std::string gl = MapDataStore::toLowerAscii(g.name);
            if (containsAny(gl, {"collectible", "treasure", "waink", "ahol", "stunt", "exploration"})) {
                if (gi < 2) g.expanded = true;
                for (int ci : g.categoryIndices) {
                    categories[ci].enabled = true;
                }
            } else if (gl.find("points of interest") != std::string::npos) {
                g.expanded = true;
                for (int ci : g.categoryIndices) {
                    std::string cl = MapDataStore::toLowerAscii(categories[ci].name);
                    if (containsAny(cl, {"safehouse", "ammu", "bank"})) {
                        categories[ci].enabled = true;
                    }
                }
            }
        }
    }

    // Fallback: if nothing matched, turn on first group
    bool anyOn = false;
    for (const auto& c : categories) if (c.enabled) { anyOn = true; break; }
    if (!anyOn && !groups.empty()) {
        groups[0].expanded = true;
        for (int ci : groups[0].categoryIndices) categories[ci].enabled = true;
    }
}

void Dataset::setAllCategories(bool enabled) {
    for (auto& c : categories) c.enabled = enabled;
}

void Dataset::toggleGroup(int groupIdx) {
    if (groupIdx < 0 || groupIdx >= static_cast<int>(groups.size())) return;
    bool anyOn = false;
    for (int ci : groups[groupIdx].categoryIndices) {
        if (categories[ci].enabled) { anyOn = true; break; }
    }
    bool next = !anyOn;
    for (int ci : groups[groupIdx].categoryIndices) {
        categories[ci].enabled = next;
    }
}

void Dataset::recountCollected(const ProgressStore& progress) {
    for (auto& c : categories) c.collectedCount = 0;
    for (const auto& m : markers) {
        if (m.catIndex >= 0 && progress.isCollected(m.progressKey)) {
            categories[m.catIndex].collectedCount++;
        }
    }
}

void Dataset::queryRect(double minTx, double minTy, double maxTx, double maxTy, std::vector<int>& outIndices) const {
    outIndices.clear();
    if (!loaded) return;
    int gx0 = std::clamp(static_cast<int>(std::floor(minTx * kGridN)), 0, kGridN - 1);
    int gx1 = std::clamp(static_cast<int>(std::floor(maxTx * kGridN)), 0, kGridN - 1);
    int gy0 = std::clamp(static_cast<int>(std::floor(minTy * kGridN)), 0, kGridN - 1);
    int gy1 = std::clamp(static_cast<int>(std::floor(maxTy * kGridN)), 0, kGridN - 1);
    for (int gy = gy0; gy <= gy1; ++gy) {
        for (int gx = gx0; gx <= gx1; ++gx) {
            const auto& cell = grid[gy * kGridN + gx];
            for (int idx : cell) {
                const auto& m = markers[idx];
                if (m.tx >= minTx && m.tx <= maxTx && m.ty >= minTy && m.ty <= maxTy) {
                    outIndices.push_back(idx);
                }
            }
        }
    }
}

bool MapDataStore::loadAll(const std::filesystem::path& baseDir) {
    progressPath = baseDir / "progress.json";
    m_filtersPath = baseDir / "filters.txt";
    progress.load(progressPath);
    bool ok1 = gamersky.loadFromJson(baseDir / "data" / "gamersky.json", MapSource::Gamersky, progress);
    bool ok2 = mapgenie.loadFromJson(baseDir / "data" / "mapgenie.json", MapSource::MapGenie, progress);
    loadFilters();
    return ok1 || ok2;
}

void MapDataStore::loadFilters() {
    m_gamerskyFilters.clear();
    m_mapgenieFilters.clear();
    m_gamerskyFiltersKnown = false;
    m_mapgenieFiltersKnown = false;
    std::ifstream f(m_filtersPath);
    std::string line;
    if (!std::getline(f, line) || line != "Leonida filters v1") return;
    while (std::getline(f, line)) {
        std::istringstream row(line);
        std::string source;
        int id;
        if (!(row >> source)) continue;
        if (source == "gs") {
            m_gamerskyFiltersKnown = true;
            if (row >> id) m_gamerskyFilters.insert(id);
        } else if (source == "mg") {
            m_mapgenieFiltersKnown = true;
            if (row >> id) m_mapgenieFilters.insert(id);
        }
    }
    auto restore = [](Dataset& ds, const std::unordered_set<int>& ids) {
        if (!ds.loaded) return;
        for (auto& category : ds.categories) category.enabled = ids.count(category.id) != 0;
    };
    if (m_gamerskyFiltersKnown) restore(gamersky, m_gamerskyFilters);
    if (m_mapgenieFiltersKnown) restore(mapgenie, m_mapgenieFilters);
}

void MapDataStore::saveFilters() {
    std::lock_guard<std::mutex> lock(m_saveMtx);
    if (m_filtersPath.empty()) return;
    auto collect = [](const Dataset& ds, std::unordered_set<int>& ids) {
        if (!ds.loaded) return;
        ids.clear();
        for (const auto& category : ds.categories) if (category.enabled) ids.insert(category.id);
    };
    collect(gamersky, m_gamerskyFilters);
    collect(mapgenie, m_mapgenieFilters);
    m_gamerskyFiltersKnown = m_gamerskyFiltersKnown || gamersky.loaded;
    m_mapgenieFiltersKnown = m_mapgenieFiltersKnown || mapgenie.loaded;
    auto tempPath = m_filtersPath;
    tempPath += L".tmp";
    std::ofstream f(tempPath, std::ios::trunc);
    if (!f.is_open()) {
        vh::log("Could not write filters: %s", tempPath.string().c_str());
        return;
    }
    f << "Leonida filters v1\n";
    if (m_gamerskyFiltersKnown) f << "gs\n";
    for (int id : m_gamerskyFilters) f << "gs " << id << '\n';
    if (m_mapgenieFiltersKnown) f << "mg\n";
    for (int id : m_mapgenieFilters) f << "mg " << id << '\n';
    f.close();
    if (!f || !MoveFileExW(tempPath.c_str(), m_filtersPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        vh::log("Could not save filters: %s", m_filtersPath.string().c_str());
        DeleteFileW(tempPath.c_str());
    }
}

bool MapDataStore::toggleCollected(const MarkerRef& ref) {
    const Marker* m = getMarker(ref);
    if (!m) return false;
    bool nowCollected = progress.toggle(m->progressKey);
    auto& ds = datasetFor(ref.source);
    if (m->catIndex >= 0 && m->catIndex < static_cast<int>(ds.categories.size())) {
        ds.categories[m->catIndex].collectedCount += nowCollected ? 1 : -1;
        if (ds.categories[m->catIndex].collectedCount < 0) ds.categories[m->catIndex].collectedCount = 0;
    }
    std::lock_guard<std::mutex> lk(m_saveMtx);
    progress.save(progressPath);
    return nowCollected;
}

bool MapDataStore::isCollected(const MarkerRef& ref) const {
    const Marker* m = getMarker(ref);
    return m && progress.isCollected(m->progressKey);
}

const Marker* MapDataStore::getMarker(const MarkerRef& ref) const {
    if (!ref.valid()) return nullptr;
    const auto& ds = datasetFor(ref.source);
    if (ref.index < 0 || ref.index >= static_cast<int>(ds.markers.size())) return nullptr;
    return &ds.markers[ref.index];
}

const Category* MapDataStore::getCategory(const MarkerRef& ref) const {
    const Marker* m = getMarker(ref);
    if (!m || m->catIndex < 0) return nullptr;
    const auto& ds = datasetFor(ref.source);
    if (m->catIndex >= static_cast<int>(ds.categories.size())) return nullptr;
    return &ds.categories[m->catIndex];
}

void MapDataStore::search(MapSource activeSource, const std::string& utf8Query,
                          double playerWx, double playerWy, bool hideCollected,
                          std::vector<MarkerRef>& outResults, size_t maxResults) const {
    outResults.clear();
    std::string q = toLowerAscii(utf8Query);
    if (q.empty()) return;

    struct Scored {
        MarkerRef ref;
        int score;
        double dist;
    };
    std::vector<Scored> hits;

    auto scanDataset = [&](const Dataset& ds) {
        if (!ds.loaded) return;
        for (int i = 0; i < static_cast<int>(ds.markers.size()); ++i) {
            const auto& m = ds.markers[i];
            if (hideCollected && progress.isCollected(m.progressKey)) continue;
            int score = 0;
            if (m.titleLower.find(q) != std::string::npos) {
                score = (m.titleLower.rfind(q, 0) == 0) ? 3 : 2;
            } else if (m.catIndex >= 0 && toLowerAscii(ds.categories[m.catIndex].name).find(q) != std::string::npos) {
                score = 2;
            } else if (!m.desc.empty() && toLowerAscii(m.desc).find(q) != std::string::npos) {
                score = 1;
            }
            if (score > 0) {
                double d = std::hypot(m.wx - playerWx, m.wy - playerWy);
                hits.push_back({{ds.source, i}, score, d});
            }
        }
    };

    if (activeSource == MapSource::Gamersky || activeSource == MapSource::Both) scanDataset(gamersky);
    if (activeSource == MapSource::MapGenie || activeSource == MapSource::Both) scanDataset(mapgenie);

    std::sort(hits.begin(), hits.end(), [](const Scored& a, const Scored& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.dist < b.dist;
    });

    if (hits.size() > maxResults) hits.resize(maxResults);
    outResults.reserve(hits.size());
    for (const auto& h : hits) outResults.push_back(h.ref);
}

void MapDataStore::totalsFor(MapSource activeSource, int& outCollected, int& outTotal) const {
    outCollected = 0;
    outTotal = 0;
    auto addDs = [&](const Dataset& ds) {
        for (const auto& c : ds.categories) {
            outTotal += c.totalCount;
            outCollected += c.collectedCount;
        }
    };
    if (activeSource == MapSource::Gamersky || activeSource == MapSource::Both) addDs(gamersky);
    if (activeSource == MapSource::MapGenie || activeSource == MapSource::Both) addDs(mapgenie);
}

}  // namespace lmap
