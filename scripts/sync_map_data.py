#!/usr/bin/env python3
"""
Syncs GTA VI Leonida interactive map data, icon atlases, and offline base tiles
from Gamersky (Chinese) and MapGenie (English) for the LeonidaMapOverlay ASI mod.

Usage:
    python sync_map_data.py [--out <dir>] [--zoom 11]
"""
import argparse
import concurrent.futures
import html
import io
import json
import math
import os
import re
import sys
import urllib.request
from pathlib import Path
from PIL import Image

UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"

# Calibrated from 99 inlier landmarks across Leonida (median residual < 9m across 15km span).
# Maps GTA VI world (wx, wy) <-> Web Mercator tile-local (tx, ty) inside z=8 tile (127, 127).
DEFAULT_CAL = {
    "ax": 3.0496009474e-05,
    "bx": 0.61589673,
    "ay": -3.0489054678e-05,
    "by": 0.52436612,
}

GROUP_COLORS = [
    "ff5e7e", "ffaa3b", "38d9a9", "4dabf7", "c070ff",
    "ffd43b", "ff6b6b", "69db7c", "74c0fc", "f783ac",
    "a9e34b", "66d9e8", "ffa94d", "b197fc", "20c997", "ff8787"
]


def http_get(url: str, referer: str | None = None, timeout: int = 25) -> bytes:
    headers = {"User-Agent": UA}
    if referer:
        headers["Referer"] = referer
    req = urllib.request.Request(url, headers=headers)
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


def http_post_json(url: str, payload: dict, referer: str, origin: str, timeout: int = 25) -> dict:
    data = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(
        url,
        data=data,
        headers={
            "User-Agent": UA,
            "Content-Type": "application/json",
            "Referer": referer,
            "Origin": origin,
        },
    )
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read().decode("utf-8", "replace"))


def strip_html(text: str | None) -> str:
    if not text:
        return ""
    s = re.sub(r"<br\s*/?>", "\n", text, flags=re.I)
    s = re.sub(r"</p\s*>", "\n", s, flags=re.I)
    s = re.sub(r"<[^>]+>", "", s)
    s = html.unescape(s)
    # Collapse excessive whitespace & newlines
    lines = [re.sub(r"[ \t]+", " ", ln).strip() for ln in s.splitlines()]
    lines = [ln for ln in lines if ln]
    return "\n".join(lines)[:900]


def lnglat_to_tile01(lng: float, lat: float) -> tuple[float, float]:
    """Convert Web Mercator (lng, lat) to normalized [0, 1] inside z=8 tile (127, 127)."""
    mx = (lng + 180.0) / 360.0
    lat_rad = math.radians(max(-85.0511, min(85.0511, lat)))
    my = (1.0 - math.log(math.tan(lat_rad) + 1.0 / math.cos(lat_rad)) / math.pi) / 2.0
    return mx * 256.0 - 127.0, my * 256.0 - 127.0


def tile01_to_world(tx: float, ty: float, cal: dict) -> tuple[float, float]:
    wx = (tx - cal["bx"]) / cal["ax"]
    wy = (ty - cal["by"]) / cal["ay"]
    return round(wx, 2), round(wy, 2)


def sync_gamersky(out_dir: Path, cal: dict) -> dict:
    print("[1/4] Fetching Gamersky GTA6 map config & landmarks (gameMapId=261)...")
    ref = "https://www.gamersky.com/tools/map/gta6/"
    orig = "https://www.gamersky.com"
    m = http_post_json("https://mapapi.gamersky.com/map/getMap", {"gameMapId": 261}, ref, orig)
    mp = m["map"]
    raw_groups = mp.get("landmarkCatalogGroups") or []

    cat_ids = []
    icon_urls: dict[str, str] = {}
    groups_out = []
    cat_meta: dict[int, dict] = {}

    for gi, g in enumerate(raw_groups):
        g_color = GROUP_COLORS[gi % len(GROUP_COLORS)]
        cats_out = []
        for c in g.get("landmarkCatalogs") or []:
            cid = int(c["id"])
            cat_ids.append(cid)
            icon_url = (c.get("iconUrl") or "").strip()
            if icon_url.startswith("//"):
                icon_url = "https:" + icon_url
            if icon_url:
                icon_urls[str(cid)] = icon_url
            entry = {
                "id": cid,
                "name": (c.get("name") or f"Cat {cid}").strip(),
                "color": g_color,
                "iconRect": [0, 0, 0, 0],
            }
            cats_out.append(entry)
            cat_meta[cid] = entry
        groups_out.append({
            "id": gi + 1,
            "name": (g.get("groupName") or f"Group {gi+1}").strip(),
            "color": g_color,
            "categories": cats_out,
        })

    # Download & stitch Gamersky category icons into a single RGBA atlas (48x48 per cell)
    print(f"      Downloading {len(icon_urls)} Gamersky category icons...")
    unique_urls = sorted(set(icon_urls.values()))
    url_to_img: dict[str, Image.Image] = {}

    def dl_icon(u: str):
        try:
            b = http_get(u, referer=ref, timeout=15)
            im = Image.open(io.BytesIO(b)).convert("RGBA")
            im.thumbnail((48, 48), Image.Resampling.LANCZOS)
            return u, im
        except Exception:
            return u, None

    with concurrent.futures.ThreadPoolExecutor(max_workers=12) as ex:
        for u, im in ex.map(dl_icon, unique_urls):
            if im is not None:
                url_to_img[u] = im

    cell = 48
    cols = 16
    rows = max(1, (len(url_to_img) + cols - 1) // cols)
    atlas = Image.new("RGBA", (cols * cell, rows * cell), (0, 0, 0, 0))
    url_to_rect: dict[str, list[int]] = {}
    for idx, (u, im) in enumerate(url_to_img.items()):
        cx = (idx % cols) * cell
        cy = (idx // cols) * cell
        ox = cx + (cell - im.width) // 2
        oy = cy + (cell - im.height) // 2
        atlas.paste(im, (ox, oy), im)
        url_to_rect[u] = [cx, cy, cell, cell]

    (out_dir / "icons").mkdir(parents=True, exist_ok=True)
    atlas.save(out_dir / "icons" / "gamersky_atlas.png", "PNG", optimize=True)
    for cid_str, u in icon_urls.items():
        if u in url_to_rect:
            cat_meta[int(cid_str)]["iconRect"] = url_to_rect[u]

    # Fetch all landmarks
    lm_res = http_post_json(
        "https://mapapi.gamersky.com/landmark/getLandmarkList",
        {
            "gameMapId": 261,
            "keyword": None,
            "catalogIdsSelected": cat_ids,
            "userLabelTypeName": None,
            "userId": "",
            "isConditionNoneEnable": False,
        },
        ref,
        orig,
        timeout=30,
    )
    raw_lms = lm_res.get("landmarks") or []
    markers_out = []
    for p in raw_lms:
        x_val = p.get("x")
        y_val = p.get("y")
        if x_val is None or y_val is None:
            continue
        lng = float(x_val)
        lat = float(y_val)
        tx, ty = lnglat_to_tile01(lng, lat)
        wx, wy = tile01_to_world(tx, ty, cal)
        cid = int(p.get("landmarkCatalogId") or 0)
        title = (p.get("name") or p.get("fullName") or "").strip()
        full_name = (p.get("fullName") or "").strip()
        if not title:
            title = full_name or f"点位 #{p.get('id')}"
        elif full_name and full_name != title and len(title) < 4:
            title = full_name
        markers_out.append({
            "id": int(p.get("id") or 0),
            "catId": cid,
            "title": title,
            "desc": strip_html(p.get("description")),
            "tx": round(tx, 7),
            "ty": round(ty, 7),
            "wx": wx,
            "wy": wy,
        })

    areas_out = []
    for a in mp.get("gameMapAreas") or []:
        ax_val = a.get("x")
        ay_val = a.get("y")
        if ax_val is None or ay_val is None:
            continue
        tx, ty = lnglat_to_tile01(float(ax_val), float(ay_val))
        wx, wy = tile01_to_world(tx, ty, cal)
        areas_out.append({
            "name": (a.get("name") or "").strip(),
            "tx": round(tx, 7),
            "ty": round(ty, 7),
            "wx": wx,
            "wy": wy,
        })

    out = {
        "source": "gamersky",
        "groups": groups_out,
        "regions": areas_out,
        "markers": markers_out,
    }
    (out_dir / "data").mkdir(parents=True, exist_ok=True)
    with open(out_dir / "data" / "gamersky.json", "w", encoding="utf-8") as f:
        json.dump(out, f, ensure_ascii=False, separators=(",", ":"))
    print(f"      Gamersky saved: {len(groups_out)} groups, {len(cat_meta)} categories, {len(markers_out)} markers, {len(url_to_img)} icons.")
    return out


def sync_mapgenie(out_dir: Path, cal: dict) -> dict:
    print("[2/4] Fetching MapGenie Leonida mapData, atlas & locations (mapId=1100)...")
    page_url = "https://mapgenie.io/grand-theft-auto-6/maps/leonida"
    page_html = http_get(page_url).decode("utf-8", "replace")
    idx = page_html.find("window.mapData = {")
    if idx < 0:
        raise RuntimeError("Could not find window.mapData in MapGenie page")
    md, _ = json.JSONDecoder().raw_decode(page_html[idx + len("window.mapData = "):])

    # Extract atlas URL dynamically from page HTML
    m_atlas = re.search(r"(https://media\.mapgenie\.io/v2/assets/prod/games/grand-theft-auto-6/icon-set/build/[^\"'\s<]+/atlas)", page_html)
    atlas_base = m_atlas.group(1) if m_atlas else "https://media.mapgenie.io/v2/assets/prod/games/grand-theft-auto-6/icon-set/build/v233/atlas"
    atlas_json = json.loads(http_get(atlas_base + ".json").decode("utf-8", "replace"))
    atlas_png = http_get(atlas_base + ".png")
    (out_dir / "icons").mkdir(parents=True, exist_ok=True)
    (out_dir / "icons" / "mapgenie_atlas.png").write_bytes(atlas_png)

    def resolve_atlas_rect(icon_name: str) -> list[int]:
        if not icon_name:
            return [0, 0, 0, 0]
        for cand in (icon_name, f"g.{icon_name}.a", f"g.{icon_name}", f"g.{icon_name}.ffffff"):
            if cand in atlas_json:
                r = atlas_json[cand]
                return [int(r["x"]), int(r["y"]), int(r["width"]), int(r["height"])]
        for k, r in atlas_json.items():
            if k.startswith(f"g.{icon_name}.") or k.endswith(f".{icon_name}"):
                return [int(r["x"]), int(r["y"]), int(r["width"]), int(r["height"])]
        return [0, 0, 0, 0]

    groups_out = []
    for gi, g in enumerate(md.get("groups") or []):
        g_color = (g.get("color") or GROUP_COLORS[gi % len(GROUP_COLORS)]).lstrip("#")
        cats_out = []
        for c in g.get("categories") or []:
            cid = int(c["id"])
            c_color = (c.get("color") or g_color).lstrip("#")
            cats_out.append({
                "id": cid,
                "name": (c.get("title") or f"Cat {cid}").strip(),
                "color": c_color,
                "iconRect": resolve_atlas_rect(c.get("icon") or ""),
            })
        groups_out.append({
            "id": int(g["id"]),
            "name": (g.get("title") or f"Group {gi+1}").strip(),
            "color": g_color,
            "categories": cats_out,
        })

    api_data = json.loads(
        http_get("https://mapgenie.io/api/v1/maps/1100/data", referer=page_url).decode("utf-8", "replace")
    )

    regions_out = []
    for r in api_data.get("regions") or []:
        cx, cy = r.get("center_x"), r.get("center_y")
        if cx is None or cy is None:
            continue
        tx, ty = lnglat_to_tile01(float(cx), float(cy))
        wx, wy = tile01_to_world(tx, ty, cal)
        regions_out.append({
            "name": (r.get("title") or "").strip(),
            "tx": round(tx, 7),
            "ty": round(ty, 7),
            "wx": wx,
            "wy": wy,
        })

    markers_out = []
    for l in api_data.get("locations") or []:
        lat_s, lng_s = l.get("latitude"), l.get("longitude")
        if lat_s is None or lng_s is None:
            continue
        tx, ty = lnglat_to_tile01(float(lng_s), float(lat_s))
        wx, wy = tile01_to_world(tx, ty, cal)
        markers_out.append({
            "id": int(l["id"]),
            "catId": int(l["category_id"]),
            "title": (l.get("title") or "").strip(),
            "desc": strip_html(l.get("description")),
            "tx": round(tx, 7),
            "ty": round(ty, 7),
            "wx": wx,
            "wy": wy,
        })

    out = {
        "source": "mapgenie",
        "groups": groups_out,
        "regions": regions_out,
        "markers": markers_out,
    }
    (out_dir / "data").mkdir(parents=True, exist_ok=True)
    with open(out_dir / "data" / "mapgenie.json", "w", encoding="utf-8") as f:
        json.dump(out, f, ensure_ascii=False, separators=(",", ":"))
    print(f"      MapGenie saved: {len(groups_out)} groups, {len(markers_out)} markers, {len(regions_out)} regions.")
    return out


def stitch_base_tiles(out_dir: Path, zoom: int = 11):
    """Stitch full Leonida base map at given zoom (z=11 -> 8x8=2048px, z=12 -> 16x16=4096px)."""
    n = 1 << (zoom - 8)
    x0 = 127 * n
    y0 = 127 * n
    tile_sz = 256
    tiles_dir = out_dir / "tiles"
    tiles_dir.mkdir(parents=True, exist_ok=True)

    themes = [
        ("day", "https://tiles.mapgenie.io/games/grand-theft-auto-6/leonida/day-v2/{z}/{y}/{x}.jpg", (47, 144, 176)),
        ("night", "https://tiles.mapgenie.io/games/grand-theft-auto-6/leonida/night-v3/{z}/{y}/{x}.jpg", (39, 41, 99)),
    ]

    for idx_t, (name, tmpl, bg) in enumerate(themes):
        print(f"[{3 + idx_t}/4] Stitching {name} base map z={zoom} ({n}x{n} tiles = {n*tile_sz}x{n*tile_sz}px)...")
        canvas = Image.new("RGB", (n * tile_sz, n * tile_sz), bg)
        coords = [(ix, iy) for iy in range(n) for ix in range(n)]

        def fetch_tile(xy):
            ix, iy = xy
            url = tmpl.format(z=zoom, x=x0 + ix, y=y0 + iy)
            try:
                b = http_get(url, timeout=20)
                return ix, iy, Image.open(io.BytesIO(b)).convert("RGB")
            except Exception:
                # Fallback to Gamersky for day tiles
                if name == "day":
                    try:
                        gurl = f"https://image.gamersky.com/webimg13/db/game_map/gta6_new/{zoom}/{x0+ix}_{y0+iy}.jpg"
                        b = http_get(gurl, referer="https://www.gamersky.com/tools/map/gta6/", timeout=20)
                        return ix, iy, Image.open(io.BytesIO(b)).convert("RGB")
                    except Exception:
                        pass
                return ix, iy, None

        ok = 0
        with concurrent.futures.ThreadPoolExecutor(max_workers=16) as ex:
            for ix, iy, im in ex.map(fetch_tile, coords):
                if im is not None:
                    canvas.paste(im, (ix * tile_sz, iy * tile_sz))
                    ok += 1

        out_path = tiles_dir / f"{name}_base.jpg"
        canvas.save(out_path, "JPEG", quality=88, optimize=True)
        print(f"      Saved {out_path} ({ok}/{len(coords)} tiles, {out_path.stat().st_size // 1024} KB)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(Path(__file__).resolve().parent.parent / "assets"))
    ap.add_argument("--zoom", type=int, default=11, help="Base stitched zoom level (11=2048px, 12=4096px)")
    args = ap.parse_args()

    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)

    cal = dict(DEFAULT_CAL)
    (out_dir / "data").mkdir(parents=True, exist_ok=True)
    with open(out_dir / "data" / "calibration.json", "w", encoding="utf-8") as f:
        json.dump(cal, f, indent=2)

    sync_gamersky(out_dir, cal)
    sync_mapgenie(out_dir, cal)
    stitch_base_tiles(out_dir, zoom=args.zoom)
    print("All LeonidaMap assets synced successfully!")


if __name__ == "__main__":
    main()
