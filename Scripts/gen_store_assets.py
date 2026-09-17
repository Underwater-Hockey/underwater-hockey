#!/usr/bin/env python3
"""
gen_store_assets.py - the App Store assets of Underwater Hockey, generated from source.

Plain CPython (numpy + Pillow, ffmpeg on PATH for the preview). No Photoshop files: the icon
is drawn from the same MK1 pusher outline the game lofts its stick from
(Source/PoolSnorkeler/SnorkelerStickMesh.cpp), captions come from Store/captions.json, and the
store screenshots are composed from real device captures in Store/raw/. Plan and shot list:
docs/app_store_assets.md.

    python3 Scripts/gen_store_assets.py icon        # 1024 master (+ dark, tinted), launcher sizes, contact sheet
    python3 Scripts/gen_store_assets.py launch      # Build/IOS/Resources/Graphics/LaunchScreenIOS.png
    python3 Scripts/gen_store_assets.py shots [--lang en] [--layout bleed|framed] [--take a]
    python3 Scripts/gen_store_assets.py preview Store/raw/preview.mov [--start 0] [--duration 25] [--poster 5]
    python3 Scripts/gen_store_assets.py check [--build]   # --build: only what goes into the archive
    python3 Scripts/gen_store_assets.py all         # icon + launch + shots (every language with captures) + check
"""
import argparse
import io
import json
import math
import os
import re
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

try:
    from PIL import ImageCms
except ImportError:  # Pillow built without littlecms: captures are then used as they are
    ImageCms = None

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, ".."))
IOS_RES = os.path.join(ROOT, "Build", "IOS", "Resources")
ICONSET = os.path.join(IOS_RES, "Assets.xcassets", "AppIcon.appiconset")
GRAPHICS = os.path.join(IOS_RES, "Graphics")
STORE = os.path.join(ROOT, "Store")
RAW = os.path.join(STORE, "raw")
OUT = os.path.join(STORE, "out")
CAPTIONS = os.path.join(STORE, "captions.json")
STICK_CPP = os.path.join(ROOT, "Source", "PoolSnorkeler", "SnorkelerStickMesh.cpp")
UE_ROOT = os.environ.get("UE_ROOT", "/Users/Shared/Epic Games/UE_5.8")

# ---- palette: the HUD's own (SnorkelerHUD.h "HUD|Style"), plus the water ------------------
PLATE_NAVY = (6, 33, 58)          # UiPlateColor
TEXT_CHALK = (242, 248, 251)      # UiTextColor
TEXT_SECONDARY = (169, 199, 214)  # UiSecondaryTextColor
ACCENT_YELLOW = (255, 210, 63)    # UiAccentColor
WATER_TOP = (26, 138, 202)
WATER_BOTTOM = (8, 36, 90)
WATER_TOP_DARK = (10, 52, 92)
WATER_BOTTOM_DARK = (3, 15, 38)
STICK_WHITE = (242, 245, 248)
STICK_WHITE_DARK = (212, 220, 228)
PUCK_BLACK = (24, 26, 30)

# ---- store specs (App Store Connect reference pages, checked 2026-09-16) --------------------
SHOT_69 = (2868, 1320)     # 6.9-inch landscape, the required set
SHOT_63 = (2622, 1206)     # 6.3-inch landscape (iPhone 16 Pro native), optional set
PREVIEW = (1920, 886)      # 6.9-inch / 6.5-inch landscape app preview
PREVIEW_SECONDS = (15, 30)
CAPTION_MAX_CHARS = 30

SS = 4  # supersampling for every vector drawing


# ============================================================================ helpers
def say(*a):
    print(*a, flush=True)


def lanczos(img, size):
    return img.resize(size, Image.Resampling.LANCZOS)


def vgrad(size, top, bottom):
    """Vertical gradient as float32 HxWx3 in 0..1."""
    w, h = size
    t = np.linspace(0.0, 1.0, h, dtype=np.float32)[:, None, None]
    top = np.asarray(top, np.float32)[None, None, :] / 255.0
    bottom = np.asarray(bottom, np.float32)[None, None, :] / 255.0
    return np.repeat(top * (1 - t) + bottom * t, w, axis=1)


def to_image(arr):
    return Image.fromarray((np.clip(arr, 0, 1) * 255 + 0.5).astype(np.uint8))


def mask_to_float(mask):
    return np.asarray(mask, np.float32)[:, :, None] / 255.0


def blur(mask, radius):
    return mask.filter(ImageFilter.GaussianBlur(radius))


def load_font(size, lang="en", bold=True):
    """The HUD's own Roboto (engine copy) so captions match the game; DroidSansFallback for
    Japanese / Chinese, like the cooked font composite; a system face as the last resort."""
    candidates = []
    if lang in ("ja", "zh"):
        candidates += [os.path.join(UE_ROOT, "Engine", "Content", "Slate", "Fonts", "DroidSansFallback.ttf"),
                       "/System/Library/Fonts/Hiragino Sans GB.ttc",
                       "/System/Library/Fonts/PingFang.ttc"]
    candidates += [os.path.join(UE_ROOT, "Engine", "Content", "Slate", "Fonts",
                                "Roboto-Bold.ttf" if bold else "Roboto-Regular.ttf"),
                   "/System/Library/Fonts/Supplemental/Arial Bold.ttf" if bold else "/System/Library/Fonts/Supplemental/Arial.ttf",
                   "/System/Library/Fonts/Helvetica.ttc"]
    for path in candidates:
        if os.path.isfile(path):
            try:
                return ImageFont.truetype(path, size)
            except OSError:
                continue
    return ImageFont.load_default()


# ============================================================================ the MK1 pusher
_STICK_FALLBACK = {
    "X": [-5.0, -3.0, 3.0, 6.5, 9.0, 12.0, 16.0, 20.0, 23.5, 25.5],
    "CentreY": [0.0, 0.0, 0.0, 0.0, 0.3, 0.8, 1.2, 0.8, -1.2, -2.0],
    "HalfWidth": [1.5, 1.5, 1.5, 1.5, 1.9, 2.5, 2.9, 3.1, 3.1, 3.0],
}


def stick_tables():
    """The station tables, read from SnorkelerStickMesh.cpp so the icon follows the mesh; the
    copy above is the fallback if the file moves or the tables are renamed."""
    tables = dict(_STICK_FALLBACK)
    try:
        src = open(STICK_CPP, encoding="utf-8").read()
        for key in ("X", "CentreY", "HalfWidth"):
            m = re.search(r"SnkStick%s\[SnkStickCount\]\s*=\s*\{([^}]*)\}" % key, src)
            if m:
                vals = [float(v.strip().rstrip("f")) for v in m.group(1).split(",") if v.strip()]
                if len(vals) == len(tables[key]) or len(vals) >= 4:
                    tables[key] = vals
        if len({len(v) for v in tables.values()}) != 1:
            tables = dict(_STICK_FALLBACK)
    except OSError:
        pass
    return tables


def catmull_rom(xs, ys, at):
    """SnkStickSpline: clamped Catmull-Rom through (xs[i], ys[i])."""
    n = len(xs)
    if at <= xs[0]:
        return ys[0]
    if at >= xs[-1]:
        return ys[-1]
    seg = 0
    while seg < n - 2 and at > xs[seg + 1]:
        seg += 1
    t = (at - xs[seg]) / max(1e-6, xs[seg + 1] - xs[seg])
    p0, p1, p2, p3 = ys[max(seg - 1, 0)], ys[seg], ys[seg + 1], ys[min(seg + 2, n - 1)]
    t2, t3 = t * t, t * t * t
    return 0.5 * ((2 * p1) + (p2 - p0) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 + (3 * p1 - p0 - 3 * p2 + p3) * t3)


def stick_outline(width_scale=1.0, spacing=0.25):
    """Closed outline of the pusher seen from above, in cm, stick frame (+X butt -> tip, hook
    toward -Y), exactly as SnkStickBuildStations lays the stations: quarter-round butt, body,
    quarter-round tip. Returns (points, tables)."""
    tb = stick_tables()
    xs, cy, hw = tb["X"], tb["CentreY"], tb["HalfWidth"]
    butt_x, tip_x = xs[0], xs[-1]
    stations = []  # (x, centre_y, half_width)
    cap_steps = 24
    butt_r = hw[0]
    for step in range(cap_steps, 0, -1):
        a = math.pi / 2 * step / cap_steps
        stations.append((butt_x - butt_r * math.sin(a), catmull_rom(xs, cy, butt_x),
                         catmull_rom(xs, hw, butt_x) * math.cos(a) * width_scale))
    steps = max(1, math.ceil((tip_x - butt_x) / spacing))
    for i in range(steps + 1):
        x = butt_x + (tip_x - butt_x) * i / steps
        stations.append((x, catmull_rom(xs, cy, x), catmull_rom(xs, hw, x) * width_scale))
    tip_r = hw[-1]
    for step in range(1, cap_steps + 1):
        a = math.pi / 2 * step / cap_steps
        stations.append((tip_x + tip_r * math.sin(a), catmull_rom(xs, cy, tip_x),
                         catmull_rom(xs, hw, tip_x) * math.cos(a) * width_scale))
    left = [(x, c - w) for (x, c, w) in stations]        # the -Y (hook) edge
    right = [(x, c + w) for (x, c, w) in reversed(stations)]
    return left + right, tb, stations


class Frame:
    """cm in the stick frame -> pixels: origin at `origin_px`, +X along `angle_deg` (image
    degrees, y down), +Y 90 deg clockwise from it (so -Y, the hook side, is anticlockwise)."""

    def __init__(self, origin_px, angle_deg, px_per_cm):
        self.o = np.asarray(origin_px, np.float64)
        a = math.radians(angle_deg)
        self.d = np.array([math.cos(a), math.sin(a)])
        self.n = np.array([-math.sin(a), math.cos(a)])
        self.s = px_per_cm

    def __call__(self, x, y):
        p = self.o + (x * self.d + y * self.n) * self.s
        return float(p[0]), float(p[1])


def draw_mark(size, bg=None, stick_rgb=STICK_WHITE, puck_rgb=PUCK_BLACK, shadow=True, return_masks=False):
    """The icon's mark: the MK1 pusher coming in from the top-right with its hook cradling the
    puck, top-down. Drawn at SS x `size` and downsampled. `bg` is a float HxWx3 background at
    the supersampled size, or None for a transparent RGBA result."""
    S = size * SS
    width_scale = 1.3   # the true 3 cm handle is 3 px at 60 px: widened a third for legibility
    outline, tb, stations = stick_outline(width_scale)
    length_cm = (tb["X"][-1] + tb["HalfWidth"][-1]) - (tb["X"][0] - tb["HalfWidth"][0])
    px_per_cm = size * 0.76 / length_cm * SS
    angle = 138.0  # butt top-right, tip bottom-left

    # The puck: an 8 cm puck is 8 px at 60 px, so the icon's is 15 cm - it has to read as a disc.
    puck_r_cm = 7.6
    # Tangent to the hook edge over the blade's bow, on the hook side, with a small gap.
    hook_edge = min(c - w for (x, c, w) in stations if 12.0 <= x <= 19.5)
    puck_cm = (15.5, hook_edge - puck_r_cm - 0.35)

    # Centre the pair: bounding box in the stick frame, then place its centre on the canvas centre.
    pts = np.array(outline)
    px = np.append(pts[:, 0], [puck_cm[0] - puck_r_cm, puck_cm[0] + puck_r_cm])
    py = np.append(pts[:, 1], [puck_cm[1] - puck_r_cm, puck_cm[1] + puck_r_cm])
    probe = Frame((0, 0), angle, 1.0)
    img_pts = np.array([probe(x, y) for x, y in zip(px, py)])
    centre_cm_img = (img_pts.min(axis=0) + img_pts.max(axis=0)) / 2
    origin = np.array([S / 2, S / 2]) - centre_cm_img * px_per_cm
    frame = Frame(origin, angle, px_per_cm)

    stick_mask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(stick_mask).polygon([frame(x, y) for x, y in outline], fill=255)
    puck_mask = Image.new("L", (S, S), 0)
    pc = frame(*puck_cm)
    pr = puck_r_cm * px_per_cm
    ImageDraw.Draw(puck_mask).ellipse([pc[0] - pr, pc[1] - pr, pc[0] + pr, pc[1] + pr], fill=255)

    if bg is None:
        canvas = np.zeros((S, S, 3), np.float32)
        alpha = np.zeros((S, S, 1), np.float32)
    else:
        canvas = bg.copy()
        alpha = None

    # Shadows: light from the top-left, so the shadow falls down-right.
    if shadow:
        off = int(0.022 * S)
        for m in (stick_mask, puck_mask):
            sh = Image.new("L", (S, S), 0)
            sh.paste(m, (off, off))
            sh = mask_to_float(blur(sh, 0.02 * S)) * 0.45
            canvas *= (1 - sh)
            if alpha is not None:
                alpha = np.maximum(alpha, sh)

    # Stick: white with a soft bevel (the blurred mask darkens the edges) and a faint lateral
    # shade toward the hook side, so it reads as a plate, not a flat cut-out.
    sm = mask_to_float(stick_mask)
    bevel = mask_to_float(blur(stick_mask, 0.006 * S))
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)
    lateral = ((xx - S / 2) * frame.n[0] + (yy - S / 2) * frame.n[1]) / (S * 0.5)
    stick_col = np.asarray(stick_rgb, np.float32)[None, None, :] / 255.0
    stick_shade = (0.80 + 0.20 * bevel) * (1.0 - 0.10 * np.clip(-lateral, 0, 1))[:, :, None]
    canvas = canvas * (1 - sm) + stick_col * stick_shade * sm

    # Puck: a flat black disc seen from above - a faint top-to-bottom grade on the face, a
    # rounded rim that catches the light top-left and falls into shade bottom-right, and one thin
    # crescent of specular along that lit rim. No radial lift: a puck is not a ball.
    pm = mask_to_float(puck_mask)
    dx, dy = (xx - pc[0]) / pr, (yy - pc[1]) / pr
    rr = np.sqrt(dx * dx + dy * dy)
    base = np.asarray(puck_rgb, np.float32) / 255.0
    toward_light = np.clip(-(dx + dy) / 1.4, 0, 1)
    away_light = np.clip((dx + dy) / 1.4, 0, 1)
    face_grade = 1.0 - 0.10 * dy
    rim_band = np.clip((rr - 0.84) / 0.16, 0, 1)
    rim_light = rim_band * toward_light * 0.30
    rim_dark = rim_band * away_light * 0.55
    crease = np.exp(-((rr - 0.84) ** 2) / 0.0005) * 0.35
    crescent = np.exp(-((rr - 0.93) ** 2) / 0.0006) * (toward_light ** 2) * 0.55
    shade = face_grade * (1.0 - rim_dark) * (1.0 - crease)
    puck_col = base[None, None, :] * shade[:, :, None] + (rim_light + crescent)[:, :, None]
    canvas = canvas * (1 - pm) + np.clip(puck_col, 0, 1) * pm

    if alpha is not None:
        alpha = np.maximum(alpha, np.maximum(sm, pm))
        rgba = np.concatenate([np.clip(canvas, 0, 1), np.clip(alpha, 0, 1)], axis=2)
        img = Image.fromarray((rgba * 255 + 0.5).astype(np.uint8))
    else:
        img = to_image(canvas)
    img = lanczos(img, (size, size))
    if return_masks:
        return img, lanczos(stick_mask, (size, size)), lanczos(puck_mask, (size, size))
    return img


def water_background(size, top, bottom, shaft=0.16):
    """Deep-water gradient with one soft light shaft from the top-left."""
    S = size * SS
    bg = vgrad((S, S), top, bottom)
    if shaft > 0:
        yy, xx = np.mgrid[0:S, 0:S].astype(np.float32) / S
        d = np.array([0.42, 0.91]); d /= np.linalg.norm(d)   # the shaft's direction, down and a little right
        rel_x, rel_y = xx - 0.22, yy + 0.05
        u = rel_x * d[0] + rel_y * d[1]
        w = -rel_x * d[1] + rel_y * d[0]
        beam = np.exp(-(w / 0.10) ** 2) * np.exp(-(u / 0.85) ** 2) * shaft
        light = np.asarray((140, 210, 240), np.float32)[None, None, :] / 255.0
        bg = bg + beam[:, :, None] * light
    return bg


def rounded_mask(size, radius_frac=0.2237):
    """iOS-style rounded square (a rounded rect is close enough to the superellipse for a contact sheet)."""
    m = Image.new("L", (size * 2, size * 2), 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, size * 2 - 1, size * 2 - 1], radius=int(size * 2 * radius_frac), fill=255)
    return m.resize((size, size), Image.Resampling.LANCZOS)


def contact_sheet(light, dark, path):
    sizes = [180, 120, 60, 40]
    pad = 40
    w = pad + sum(s + pad for s in sizes)
    row_h = max(sizes) + pad
    sheet = Image.new("RGB", (w, row_h * 3 + pad), (245, 245, 247))
    d = ImageDraw.Draw(sheet)
    rows = [((235, 236, 240), light, "light"), ((18, 18, 22), light, "light on dark"), ((18, 18, 22), dark, "dark variant")]
    for r, (bgc, icon, label) in enumerate(rows):
        y0 = pad + r * row_h
        d.rectangle([0, y0 - pad // 2, w, y0 + row_h - pad // 2], fill=bgc)
        x = pad
        for s in sizes:
            tile = lanczos(icon, (s, s))
            sheet.paste(tile, (x, y0 + (max(sizes) - s) // 2), rounded_mask(s))
            x += s + pad
        d.text((pad, y0 + max(sizes) - 4), label, fill=(120, 120, 130) if r == 0 else (200, 200, 210), font=load_font(14))
    sheet.save(path)


def cmd_icon(args):
    os.makedirs(ICONSET, exist_ok=True)
    os.makedirs(GRAPHICS, exist_ok=True)
    os.makedirs(OUT, exist_ok=True)
    size = 1024
    say("icon: light")
    light = draw_mark(size, bg=water_background(size, WATER_TOP, WATER_BOTTOM))
    say("icon: dark")
    dark = draw_mark(size, bg=water_background(size, WATER_TOP_DARK, WATER_BOTTOM_DARK, shaft=0.08),
                     stick_rgb=STICK_WHITE_DARK)
    say("icon: tinted")
    mark, stick_m, puck_m = draw_mark(size, bg=None, shadow=False, return_masks=True)
    # Tinted: a grayscale image with transparency; iOS lays its own tint gradient behind and over it.
    gray = np.zeros((size, size), np.float32)
    gray += np.asarray(stick_m, np.float32) / 255.0 * 0.92
    gray += np.asarray(puck_m, np.float32) / 255.0 * 0.42
    alpha = np.maximum(np.asarray(stick_m, np.float32), np.asarray(puck_m, np.float32))
    tinted = Image.fromarray(np.dstack([(np.clip(gray, 0, 1) * 255).astype(np.uint8)] * 3 + [alpha.astype(np.uint8)]))

    light.save(os.path.join(ICONSET, "Icon1024.png"))
    dark.save(os.path.join(ICONSET, "Icon1024-dark.png"))
    tinted.save(os.path.join(ICONSET, "Icon1024-tinted.png"))
    for name, px in (("IPhoneIcon60@2x.png", 120), ("IPadIcon76@2x.png", 152), ("IPadIcon83.5@2x.png", 167)):
        lanczos(light, (px, px)).save(os.path.join(ICONSET, name))
    light.save(os.path.join(GRAPHICS, "Icon1024.png"))
    for name, px in (("Icon60@2x.png", 120), ("Icon76@2x.png", 152), ("Icon83.5@2x.png", 167)):
        lanczos(light, (px, px)).save(os.path.join(GRAPHICS, name))
    write_iconset_contents()
    contact_sheet(light, dark, os.path.join(OUT, "icon_contact.png"))
    say("icon: wrote", ICONSET, "and", GRAPHICS, "- contact sheet Store/out/icon_contact.png")


def write_iconset_contents():
    """Single-size 'universal ios' 1024 entries (light / dark / tinted, Xcode 14+), with the legacy
    per-size iPhone / iPad entries kept so UE 5.8's generated project still finds what it expects."""
    contents = {
        "images": [
            {"filename": "Icon1024.png", "idiom": "universal", "platform": "ios", "size": "1024x1024"},
            {"appearances": [{"appearance": "luminosity", "value": "dark"}],
             "filename": "Icon1024-dark.png", "idiom": "universal", "platform": "ios", "size": "1024x1024"},
            {"appearances": [{"appearance": "luminosity", "value": "tinted"}],
             "filename": "Icon1024-tinted.png", "idiom": "universal", "platform": "ios", "size": "1024x1024"},
            {"size": "60x60", "idiom": "iphone", "filename": "IPhoneIcon60@2x.png", "scale": "2x"},
            {"size": "76x76", "idiom": "ipad", "filename": "IPadIcon76@2x.png", "scale": "2x"},
            {"size": "83.5x83.5", "idiom": "ipad", "filename": "IPadIcon83.5@2x.png", "scale": "2x"},
            {"size": "1024x1024", "idiom": "ios-marketing", "filename": "Icon1024.png", "scale": "1x"},
        ],
        "info": {"author": "xcode", "version": 1},
    }
    with open(os.path.join(ICONSET, "Contents.json"), "w") as f:
        json.dump(contents, f, indent=2)
        f.write("\n")


def cmd_launch(args):
    """A flat field in the home menu's plate navy with the mark centred, no text: the storyboard
    letterboxes or crops a square, and a flat field survives either without an edge."""
    size = 2048
    img = Image.new("RGB", (size, size), PLATE_NAVY)
    mark_px = int(size * 0.26)
    mark = draw_mark(1024, bg=None, shadow=True)
    mark = lanczos(mark, (mark_px, mark_px))
    img.paste(mark, ((size - mark_px) // 2, (size - mark_px) // 2), mark)
    os.makedirs(GRAPHICS, exist_ok=True)
    path = os.path.join(GRAPHICS, "LaunchScreenIOS.png")
    img.save(path)
    say("launch: wrote", path)


# ============================================================================ screenshots
def to_srgb(img):
    """iOS captures carry a Display P3 profile; convert to sRGB so the store shows the colours
    the phone showed, then drop the profile and any alpha."""
    icc = img.info.get("icc_profile")
    if icc and ImageCms is not None:
        try:
            src = ImageCms.ImageCmsProfile(io.BytesIO(icc))
            dst = ImageCms.createProfile("sRGB")
            img = ImageCms.profileToProfile(img.convert("RGB"), src, dst, outputMode="RGB")
        except Exception as e:  # noqa: BLE001 - a bad profile is not worth failing the batch
            say("  warning: colour conversion skipped:", e)
            img = img.convert("RGB")
    else:
        img = img.convert("RGB")
    img.info.pop("icc_profile", None)
    return img


def load_captions():
    with open(CAPTIONS, encoding="utf-8") as f:
        return json.load(f)


PICKS = os.path.join(STORE, "picks.json")


def find_capture(key, take=None):
    """The chosen take for a shot: Store/picks.json maps a key to a file under Store/raw (e.g.
    "device/photo_dive_3.png", what the hands-free PhotoMode runs produce); otherwise
    Store/raw/<key>.png, or <key>_<take>.png; with no take, the first take alphabetically."""
    if not os.path.isdir(RAW):
        return None
    if os.path.isfile(PICKS):
        try:
            picks = json.load(open(PICKS, encoding="utf-8"))
        except ValueError:
            picks = {}
        chosen = picks.get(key)
        if chosen:
            path = chosen if os.path.isabs(chosen) else os.path.join(RAW, chosen)
            if os.path.isfile(path):
                return path
            say("  warning: picks.json names a missing file for %s: %s" % (key, chosen))
    names = sorted(n for n in os.listdir(RAW) if n.lower().endswith((".png", ".jpg", ".jpeg")))
    if take:
        for n in names:
            if os.path.splitext(n)[0] == "%s_%s" % (key, take):
                return os.path.join(RAW, n)
    for n in names:
        stem = os.path.splitext(n)[0]
        if stem == key or (stem.startswith(key + "_") and len(stem) > len(key) + 1):
            return os.path.join(RAW, n)
    return None


def cover(img, size):
    """Scale to cover `size`, centre-crop the rest."""
    w, h = img.size
    scale = max(size[0] / w, size[1] / h)
    scaled = lanczos(img, (max(size[0], round(w * scale)), max(size[1], round(h * scale))))
    x = (scaled.size[0] - size[0]) // 2
    y = (scaled.size[1] - size[1]) // 2
    return scaled.crop((x, y, x + size[0], y + size[1]))


def draw_caption(img, text, sub, lang, anchor="bl", scale=1.0, offset=(0, 0)):
    """The HUD's own plate: translucent navy, rounded, Roboto Bold headline in chalk, an optional
    secondary line. `anchor` is bl / tl / tr / br / bc; margins stay inside the outer 5 %."""
    W, H = img.size
    margin = int(0.05 * W)
    head_px = int(0.082 * H * scale)
    sub_px = int(0.040 * H * scale)
    head_font = load_font(head_px, lang)
    sub_font = load_font(sub_px, lang, bold=False)
    pad_x, pad_y, gap = int(head_px * 0.55), int(head_px * 0.38), int(head_px * 0.22)
    hb = head_font.getbbox(text)
    tw, th = hb[2] - hb[0], hb[3] - hb[1]
    sw = sh = 0
    if sub:
        sb = sub_font.getbbox(sub)
        sw, sh = sb[2] - sb[0], sb[3] - sb[1]
    pw = max(tw, sw) + 2 * pad_x
    ph = th + (gap + sh if sub else 0) + 2 * pad_y
    if anchor[0] == "b":
        y0 = H - margin - ph
    elif anchor[0] == "m":
        y0 = (H - ph) // 2
    else:
        y0 = margin
    if anchor[1] == "l":
        x0 = margin
    elif anchor[1] == "r":
        x0 = W - margin - pw
    else:
        x0 = (W - pw) // 2

    x0 += int(offset[0])
    y0 += int(offset[1])
    overlay = Image.new("RGBA", img.size, (0, 0, 0, 0))
    od = ImageDraw.Draw(overlay)
    od.rounded_rectangle([x0, y0, x0 + pw, y0 + ph], radius=int(head_px * 0.28), fill=PLATE_NAVY + (196,))
    out = Image.alpha_composite(img.convert("RGBA"), overlay)
    d = ImageDraw.Draw(out)
    tx, ty = x0 + pad_x - hb[0], y0 + pad_y - hb[1]
    d.text((tx + 3, ty + 3), text, font=head_font, fill=(0, 0, 0, 120))
    d.text((tx, ty), text, font=head_font, fill=TEXT_CHALK + (255,))
    if sub:
        sb = sub_font.getbbox(sub)
        d.text((x0 + pad_x - sb[0], y0 + pad_y + th + gap - sb[1]), sub, font=sub_font, fill=TEXT_SECONDARY + (255,))
    return out.convert("RGB")


def compose_bleed(raw, cap, sub, lang, anchor, scale=1.0, offset=(0, 0)):
    return draw_caption(cover(raw, SHOT_69), cap, sub, lang, anchor, scale, offset)


def compose_framed(raw, cap, sub, lang, anchor):
    """Navy field, headline band on top, the capture inside a neutral rounded-corner phone
    silhouette (no Apple product art)."""
    W, H = SHOT_69
    img = Image.new("RGB", (W, H), PLATE_NAVY)
    band = int(H * 0.22)
    screen_h = H - band - int(H * 0.06)
    screen_w = int(screen_h * raw.size[0] / raw.size[1])
    if screen_w > W - int(W * 0.08):
        screen_w = W - int(W * 0.08)
        screen_h = int(screen_w * raw.size[1] / raw.size[0])
    scaled = lanczos(raw, (screen_w, screen_h))
    x0, y0 = (W - screen_w) // 2, band
    bezel = int(H * 0.012)
    frame = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ImageDraw.Draw(frame).rounded_rectangle([x0 - bezel, y0 - bezel, x0 + screen_w + bezel, y0 + screen_h + bezel],
                                            radius=int(H * 0.06), fill=(14, 20, 30, 255))
    img = Image.alpha_composite(img.convert("RGBA"), frame).convert("RGB")
    corner = Image.new("L", scaled.size, 0)
    ImageDraw.Draw(corner).rounded_rectangle([0, 0, screen_w - 1, screen_h - 1], radius=int(H * 0.05), fill=255)
    img.paste(scaled, (x0, y0), corner)
    # Headline centred in the band, no plate (the band is the plate).
    head_font = load_font(int(H * 0.085), lang)
    d = ImageDraw.Draw(img)
    hb = head_font.getbbox(cap)
    tw, th = hb[2] - hb[0], hb[3] - hb[1]
    ty = (band - th) // 2 - hb[1] - (int(H * 0.02) if sub else 0)
    d.text(((W - tw) // 2 - hb[0], ty), cap, font=head_font, fill=TEXT_CHALK)
    if sub:
        sub_font = load_font(int(H * 0.036), lang, bold=False)
        sb = sub_font.getbbox(sub)
        d.text(((W - (sb[2] - sb[0])) // 2 - sb[0], ty + th + int(H * 0.025)), sub, font=sub_font, fill=TEXT_SECONDARY)
    return img


def cmd_shots(args):
    data = load_captions()
    langs = [args.lang] if args.lang else list(data["languages"])
    layout = args.layout or data.get("layout", "bleed")
    written = 0
    for lang in langs:
        out69 = os.path.join(OUT, lang, "6.9")
        out63 = os.path.join(OUT, lang, "6.3")
        os.makedirs(out69, exist_ok=True)
        os.makedirs(out63, exist_ok=True)
        for index, shot in enumerate(data["shots"], start=1):
            key = shot["key"]
            path = find_capture(key, args.take)
            if not path:
                say("shots[%s]: %02d %s - no capture in Store/raw (skipped)" % (lang, index, key))
                continue
            cap = shot["captions"].get(lang) or shot["captions"]["en"]
            sub = (shot.get("subtitles") or {}).get(lang, "") if shot.get("subtitles") else ""
            raw = to_srgb(Image.open(path))
            if raw.size[0] < raw.size[1]:
                raw = raw.rotate(90, expand=True)
            if shot.get("layout", layout) == "framed":
                img = compose_framed(raw, cap, sub, lang, shot.get("anchor", "bl"))
            else:
                img = compose_bleed(raw, cap, sub, lang, shot.get("anchor", "bl"), float(shot.get("scale", 1.0)),
                                    tuple(shot.get("offset", (0, 0))))
            name = "%02d_%s.png" % (index, key)
            img.save(os.path.join(out69, name), optimize=True)
            # Optional native 6.3-inch set: the capture itself, only if it already is that size.
            if raw.size == SHOT_63:
                raw.save(os.path.join(out63, name), optimize=True)
            written += 1
            say("shots[%s]: wrote %s (%s)" % (lang, name, os.path.basename(path)))
    say("shots: %d images" % written)


# ============================================================================ preview
def ffprobe(path):
    try:
        out = subprocess.check_output(["ffprobe", "-v", "error", "-print_format", "json", "-show_streams",
                                       "-show_format", path], text=True)
        return json.loads(out)
    except (OSError, subprocess.CalledProcessError, ValueError):
        return None


def cmd_preview(args):
    src = args.source
    info = ffprobe(src)
    if not info:
        sys.exit("preview: ffprobe could not read %s (is ffmpeg installed?)" % src)
    has_audio = any(s.get("codec_type") == "audio" for s in info["streams"])
    duration = min(float(args.duration), PREVIEW_SECONDS[1])
    os.makedirs(OUT, exist_ok=True)
    dst = os.path.join(OUT, "preview_%dx%d.mp4" % PREVIEW)
    W, H = PREVIEW
    vf = "scale=%d:%d:force_original_aspect_ratio=increase:flags=lanczos,crop=%d:%d,fps=30,format=yuv420p" % (W, H, W, H)
    cmd = ["ffmpeg", "-y", "-ss", str(args.start), "-t", str(duration), "-i", src]
    if not has_audio:
        # Apple wants an enabled stereo track: a silent one keeps the file within spec.
        cmd += ["-f", "lavfi", "-t", str(duration), "-i", "anullsrc=r=48000:cl=stereo"]
    cmd += ["-vf", vf, "-c:v", "libx264", "-profile:v", "high", "-level", "4.0", "-b:v", "11M",
            "-maxrate", "12M", "-bufsize", "24M", "-c:a", "aac", "-b:a", "256k", "-ar", "48000", "-ac", "2",
            "-movflags", "+faststart", "-shortest", dst]
    say("preview:", " ".join(cmd))
    subprocess.check_call(cmd)
    poster = os.path.join(OUT, "preview_poster.png")
    subprocess.check_call(["ffmpeg", "-y", "-ss", str(args.poster), "-i", dst, "-frames:v", "1", poster],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    say("preview: wrote", dst, "- poster frame at %ss:" % args.poster, poster)
    say("preview: in App Store Connect set the poster frame to %s s" % args.poster)


# ============================================================================ check
class Check:
    def __init__(self):
        self.fails = []
        self.notes = []

    def ok(self, cond, msg):
        (self.notes if cond else self.fails).append(("ok  " if cond else "FAIL") + " " + msg)
        return cond


def check_image(c, path, size=None, alpha_allowed=False, label=None):
    label = label or os.path.relpath(path, ROOT)
    if not c.ok(os.path.isfile(path), "%s exists" % label):
        return
    img = Image.open(path)
    if size:
        c.ok(img.size == tuple(size), "%s is %dx%d (is %dx%d)" % (label, size[0], size[1], img.size[0], img.size[1]))
    has_alpha = img.mode in ("RGBA", "LA", "P") and ("transparency" in img.info or img.mode != "P")
    if alpha_allowed:
        c.ok(img.mode == "RGBA", "%s has alpha (tinted variant)" % label)
    else:
        c.ok(not has_alpha, "%s has no alpha" % label)


def cmd_check(args):
    c = Check()
    for name in ("Icon1024.png", "IPhoneIcon60@2x.png", "IPadIcon76@2x.png", "IPadIcon83.5@2x.png"):
        px = {"Icon1024.png": 1024, "IPhoneIcon60@2x.png": 120, "IPadIcon76@2x.png": 152, "IPadIcon83.5@2x.png": 167}[name]
        check_image(c, os.path.join(ICONSET, name), (px, px))
    check_image(c, os.path.join(ICONSET, "Icon1024-dark.png"), (1024, 1024))
    check_image(c, os.path.join(ICONSET, "Icon1024-tinted.png"), (1024, 1024), alpha_allowed=True)
    for name, px in (("Icon1024.png", 1024), ("Icon60@2x.png", 120), ("Icon76@2x.png", 152), ("Icon83.5@2x.png", 167)):
        check_image(c, os.path.join(GRAPHICS, name), (px, px))
    check_image(c, os.path.join(GRAPHICS, "LaunchScreenIOS.png"), (2048, 2048))
    contents = os.path.join(ICONSET, "Contents.json")
    if c.ok(os.path.isfile(contents), "Contents.json exists"):
        try:
            data = json.load(open(contents))
            names = {e.get("filename") for e in data.get("images", [])}
            c.ok(all(os.path.isfile(os.path.join(ICONSET, n)) for n in names if n), "every Contents.json file is present")
        except ValueError:
            c.ok(False, "Contents.json parses")

    if not args.build:
        if os.path.isfile(CAPTIONS):
            data = load_captions()
            for shot in data["shots"]:
                for lang, cap in shot["captions"].items():
                    c.ok(len(cap) <= CAPTION_MAX_CHARS, "caption %s/%s is %d chars (max %d)" % (shot["key"], lang, len(cap), CAPTION_MAX_CHARS))
            for lang in data["languages"]:
                d69 = os.path.join(OUT, lang, "6.9")
                if not os.path.isdir(d69):
                    continue
                files = sorted(n for n in os.listdir(d69) if n.lower().endswith((".png", ".jpg", ".jpeg")))
                c.ok(1 <= len(files) <= 10, "%s/6.9: %d screenshots (1 to 10)" % (lang, len(files)))
                for n in files:
                    check_image(c, os.path.join(d69, n), SHOT_69)
                d63 = os.path.join(OUT, lang, "6.3")
                if os.path.isdir(d63):
                    for n in sorted(os.listdir(d63)):
                        if n.lower().endswith(".png"):
                            check_image(c, os.path.join(d63, n), SHOT_63)
        else:
            c.ok(False, "Store/captions.json exists")
        mp4 = os.path.join(OUT, "preview_%dx%d.mp4" % PREVIEW)
        if os.path.isfile(mp4):
            info = ffprobe(mp4)
            if c.ok(info is not None, "preview readable by ffprobe"):
                v = next((s for s in info["streams"] if s.get("codec_type") == "video"), {})
                a = [s for s in info["streams"] if s.get("codec_type") == "audio"]
                dur = float(info["format"].get("duration", 0))
                c.ok((v.get("width"), v.get("height")) == PREVIEW, "preview is %dx%d" % PREVIEW)
                c.ok(PREVIEW_SECONDS[0] <= dur <= PREVIEW_SECONDS[1] + 0.5, "preview is %.1f s (15 to 30)" % dur)
                c.ok(v.get("codec_name") == "h264", "preview is H.264")
                c.ok(len(a) == 1 and a[0].get("channels") == 2, "preview has one stereo audio track")
                c.ok(os.path.getsize(mp4) < 500 * 1024 * 1024, "preview under 500 MB")
                num, _, den = (v.get("avg_frame_rate") or "30/1").partition("/")
                try:
                    c.ok(float(num) / float(den or 1) <= 30.01, "preview at 30 fps or less")
                except (ValueError, ZeroDivisionError):
                    pass
        else:
            c.notes.append("note preview not built (optional)")

    for line in c.notes + c.fails:
        say(line)
    say("check: %d failures" % len(c.fails))
    sys.exit(1 if c.fails else 0)


def cmd_all(args):
    cmd_icon(args)
    cmd_launch(args)
    args.lang = None
    args.take = None
    args.layout = None
    cmd_shots(args)
    args.build = False
    cmd_check(args)


# ============================================================================ main
def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("icon").set_defaults(fn=cmd_icon)
    sub.add_parser("launch").set_defaults(fn=cmd_launch)
    s = sub.add_parser("shots")
    s.add_argument("--lang", default=None, help="one language code (default: every language in captions.json)")
    s.add_argument("--layout", choices=("bleed", "framed"), default=None)
    s.add_argument("--take", default=None, help="which take of each shot (Store/raw/<key>_<take>.png)")
    s.set_defaults(fn=cmd_shots)
    s = sub.add_parser("preview")
    s.add_argument("source")
    s.add_argument("--start", type=float, default=0.0)
    s.add_argument("--duration", type=float, default=25.0)
    s.add_argument("--poster", type=float, default=5.0)
    s.set_defaults(fn=cmd_preview)
    s = sub.add_parser("check")
    s.add_argument("--build", action="store_true", help="only the icon set and launch screen (what the archive carries)")
    s.set_defaults(fn=cmd_check)
    sub.add_parser("all").set_defaults(fn=cmd_all)
    args = p.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
