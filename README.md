# Leonida Interactive Map Overlay (GTA VI PC / ViceHook)

> **⚠️ Important Notices / 重要声明**
> - **100% AI-Generated / 全 AI 生成**：This entire project (C++ source code, Direct2D/DirectComposition overlay, data sync pipeline, UI, and documentation) was **generated entirely by AI**.
> - **No Planned Updates — Free to Fork & Modify / 预计不会更新，可任意拿去修改**：Released under the permissive **MIT License**. You are completely free to fork, modify, redistribute, or extract any part of this project for your own needs. **No ongoing maintenance or future updates are planned** — if you want additional features, fixes, updated map data, or offsets for other builds/ports, feel free to fork this repo and customize it yourself!
> - **No Game Files Included / 不包含任何游戏本体文件**：Contains only open-source C++ mod code, Python sync scripts, and third-party interactive map metadata/icons.

An in-game interactive collectibles & POI map overlay `.asi` plugin for **GTA VI PC ports** (`LarpCity` / `larp` + `ViceHook.dll`), combining **MapGenie (English)** and **Gamersky (Chinese)** datasets (~8,900+ markers), with **live English / 简体中文 UI switching**, collection progress tracking, search, walkthrough cards, and safe ground-probed teleportation.

![Native World Map Direct Overlay Screenshot](docs/screenshots/native_overlay.png)

---

## Two Editions Included / 两个版本的区别

This repository provides **two independent `.asi` editions** that share the exact same `mods\LeonidaMap\` data folder and `progress.json` collection checklist. **Install only ONE `.asi` at a time** inside your `mods\` folder.

| Feature / 特性 | Edition 1: Native Map Overlay (`LeonidaNativeMap.asi`) ⭐ Recommended | Edition 2: Standalone Interactive Map (`LeonidaMap.asi`) |
|---|---|---|
| **How it works / 实现方式** | **Projects markers 1:1 directly onto GTA VI's native world map** via read-only `MapCam` / `grcViewport` matrix reading (zero code hooks, no duplicate base map) | Draws an **independent full-screen interactive map + corner radar minimap** using bundled `4096×4096` Day/Night maps + optional online HD tiles (`z=13..15`) |
| **Control UI / 控制方式** | Click-through on native map + compact left-side floating Control Menu (`N`) & hover detail card | Full standalone modal map (`N`) with left filter sidebar, detail card, and rotating/North-up corner minimap (`O`) |
| **Input / 输入兼容** | **Pure Keyboard & Mouse** — intentionally removes all gamepad bindings so controller inputs are never hijacked from GTA VI | **Keyboard/Mouse + Full Gamepad** (Xbox & PlayStation via ViceHook SDL3/XInput: `LB+↓` map, `LB+↑` minimap, sticks, triggers, D-pad snap) |
| **Motion Sync / 平移同步** | Tear-free matrix double-read + waitable DXGI swapchain (`MaxFrameLatency=1`) + live-tunable motion-sync buffer (`[` / `]` ±5ms) | Self-rendered smooth 60–144 FPS canvas |
| **UI Language / 界面语言** | **English / 简体中文** (auto-detected on first launch + 1-click `EN`/`中文` switch, saved to `.ini`) | **English / 简体中文** (auto-detected on first launch + 1-click `EN`/`中文` switch, saved to `.ini`) |
| **Build Dependency / 版本依赖** | Native camera offsets target GTA VI Xbox Series build `1.0.2.1` (`1794606036`); falls back gracefully if build differs | **No camera memory offsets needed** — uses only ViceHook natives (player/waypoint coords), more resilient across different builds |
| **Asset Size / 资源体积** | Light (~2.8 MB: `data/` + `icons/` only, no base map tiles needed) | Standard (~4.4 MB: `data/` + `icons/` + `tiles/day_base.jpg` & `night_base.jpg`) |

---

## Data Sources & Credits / 数据来源与致谢

- **MapGenie GTA VI Leonida Interactive Map** (`https://mapgenie.io/grand-theft-auto-6/maps/leonida`, `mapId=1100`): English collectibles, POIs, regions (4,256 markers, 149 categories, 112 regions), official icon sprite atlas, and Day/Night map tiles.
- **Gamersky GTA VI Interactive Map / 游民星空 GTA6 全收集互动地图** (`https://www.gamersky.com/tools/map/gta6/`, `gameMapId=261`): Chinese collectibles, POIs, walkthrough notes, and icons (4,652 markers, 109 categories, 36 regions).
- **Coordinate Calibration & Ecosystem**: World-to-tile affine calibration derived from 99 landmark pairs referenced from the `Kerosene` community location list (`median residual < 9 m` across Leonida); built for `ViceHook.dll` and tested on `LarpCity` (`larp-v1.3.1-rc4` / `larp-amd`).
- All map data, icons, and artwork belong to their respective owners (MapGenie, Gamersky, Rockstar Games). To refresh map data yourself, run `python scripts/sync_map_data.py`.

---

## Installation / 安装步骤

1. Ensure your GTA VI PC port has **`ViceHook.dll`** installed inside the `mods\` folder.
2. Download **ONE** of the two release archives (or build from source below):
   - **Native Overlay (Recommended)**: Copy `LeonidaNativeMap.asi` and the `LeonidaMap\` folder (`data\` + `icons\`) into your game's `mods\` directory.
   - **Standalone Map**: Copy `LeonidaMap.asi` and the `LeonidaMap\` folder (`data\` + `icons\` + `tiles\`) into your game's `mods\` directory.
   ```text
   <larp-folder>\
   └── mods\
       ├── ViceHook.dll
       ├── LeonidaNativeMap.asi        <-- OR LeonidaMap.asi (pick one!)
       └── LeonidaMap\
           ├── data\                   (gamersky.json, mapgenie.json, calibration.json)
           ├── icons\                  (gamersky_atlas.png, mapgenie_atlas.png)
           └── tiles\                  (only needed for Standalone LeonidaMap.asi)
   ```
3. Launch the game. First run automatically selects **English** on non-Chinese Windows or **简体中文** on Chinese Windows — switch anytime via the **`EN` / `中文`** button inside the overlay.

---

## Controls / 操作说明

### Edition 1: Native Map Overlay (`LeonidaNativeMap.asi` — Keyboard & Mouse Only)
| Key | Action | 说明 |
|---|---|---|
| `M` (game) | Open GTA VI native world map (pins project automatically) | 正常打开游戏原生地图，点位自动叠加 |
| Hover Mouse | Highlight pin & show walkthrough detail card | 悬停点位高亮并弹出右侧攻略卡 |
| `N` | Toggle left-side Control Menu (Filters / Search / Settings) | 打开 / 关闭左侧悬浮控制菜单 |
| `O` | Toggle all overlay markers ON / OFF | 一键显示 / 隐藏所有叠加点位 |
| `C` | Mark / unmark hovered or pinned marker as Collected | 标记 / 取消当前点位「已收集」 |
| `G` | Safe ground-probed teleport to hovered or pinned marker | 安全传送至当前悬停或锁定点位 |
| `Tab` | Cycle data source (Gamersky ZH → MapGenie EN → Merged) | 切换数据源（游民中文 / MapGenie 英文 / 双源合并） |
| `[` / `]` | Live-tune motion-sync delay (`-5ms` / `+5ms`, auto-saved) | 实时微调移动同步延迟（点位超前按 `]`，落后按 `[`） |
| `Esc` / Click map | Close Control Menu and return focus to game map | 关闭控制菜单并交还焦点给游戏地图 |

### Edition 2: Standalone Interactive Map (`LeonidaMap.asi` — KB/M + Gamepad)
| Keyboard / Mouse | Gamepad (Xbox / PS) | Action | 说明 |
|---|---|---|---|
| `N` | `LB + ↓` (`L1 + ↓`) | Open / close Standalone Big Map | 打开 / 关闭独立大地图 |
| `O` | `LB + ↑` (`L1 + ↑`) | Toggle corner radar minimap | 开关角落雷达小地图 |
| — | `LB + →` (`L1 + →`) | Cycle minimap zoom & rotation | 切换小地图缩放与北上/旋转 |
| Drag / Wheel | `L-Stick` / `LT` `RT` | Pan & zoom map | 平移与缩放地图 |
| Left-Click / Dbl-Click | `D-Pad` snap / `A` | Select pin / toggle collected | 选中点位 / 标记已收集 |
| Right-Click / `G` | `X` (`□`) | Safe teleport to marker or cursor | 安全传送到点位或光标处 |
| `Space` / `Tab` / `T` / `/` | `Y` / `RB` / `R3` / `LB` | Recenter / Source / Day-Night / Sidebar | 定位玩家 / 切源 / 日夜 / 侧栏 |

---

## Building from Source / 从源码编译

Requires **Visual Studio 2022 (MSVC x64)** and **CMake 3.20+** (zero third-party C++ dependencies; links only standard Windows SDK Direct3D11 / Direct2D / DirectComposition / WIC libraries, static `/MT` CRT):

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
```

Outputs in `build\Release\`:
- `LeonidaNativeMap.asi` + `leonida_native_verify.exe`
- `LeonidaMap.asi` + `leonida_verify.exe`

To re-sync latest marker data & icons from Gamersky + MapGenie:
```powershell
pip install pillow
python scripts/sync_map_data.py --zoom 12
```

---

## License & Verification / 许可与平台验证

Released under the [MIT License](LICENSE). Feel free to fork, modify, and redistribute freely.

portwatch-verify-hgnx9vrvyuwu
