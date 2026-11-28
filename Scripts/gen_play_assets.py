#!/usr/bin/env python3
"""gen_play_assets.py - Google Play artwork and Android launcher icons for Underwater Hockey.

The App Store (iOS) assets are made by Scripts/gen_store_assets.py; this script is the Google
Play / Android side.

Plain CPython + Pillow (the same toolchain as Scripts/gen_assets.py). Everything is drawn
procedurally, so it is reproducible from source like the rest of the project.

    python Scripts/gen_play_assets.py               icon + feature graphic + launcher icons
    python Scripts/gen_play_assets.py shots DIR     turn raw gameplay screenshots in DIR into
                                                    Play-ready 1920x1080 PNGs

Outputs
    Store/google-play/icon-512.png                 Play Console hi-res icon (512x512, no alpha)
    Store/google-play/feature-graphic.png          Play Console feature graphic (1024x500)
    Build/Android/res/drawable*/icon.png           launcher icons UE packages into the .aab
    Store/google-play/screenshots/out/*.png        (shots) 16:9 landscape screenshots

Screenshots must show the real game, so they are not drawn here: capture them in the editor
(PIE, then the console command `HighResShot 1920x1080`, files land in Saved/Screenshots/) or with
Content/Python/claude_recorder.py, then run the `shots` command on that folder.
"""

from __future__ import annotations

import math
import random
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parent.parent
PLAY = ROOT / "Store" / "google-play"
RES = ROOT / "Build" / "Android" / "res"

# Palette: pool water, tile grout, CMAS court yellow, white team cap, black puck.
DEEP = (6, 46, 92)
MID = (12, 104, 168)
SHALLOW = (64, 178, 222)
LINE = (255, 214, 10)
PUCK = (24, 26, 30)
WHITE = (245, 248, 250)

# Launcher icon sizes UE reads from Build/Android/res (legacy, non-adaptive icons).
DENSITIES = {
    "drawable": 192,
    "drawable-mdpi": 48,
    "drawable-hdpi": 72,
    "drawable-xhdpi": 96,
    "drawable-xxhdpi": 144,
    "drawable-xxxhdpi": 192,
}

FONT_CANDIDATES = [
    "/usr/share/fonts/opentype/inter/InterDisplay-Black.otf",
    "/usr/share/fonts/opentype/inter/Inter-Black.otf",
    "/usr/share/fonts/opentype/inter/Inter-Bold.otf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    "C:/Windows/Fonts/seguibl.ttf",
    "C:/Windows/Fonts/segoeuib.ttf",
    "C:/Windows/Fonts/arialbd.ttf",
    "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
]


def font(size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    for f in FONT_CANDIDATES:
        if Path(f).exists():
            return ImageFont.truetype(f, size)
    return ImageFont.load_default()


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def water(w: int, h: int, seed: int = 7) -> Image.Image:
    """Top-down pool floor: vertical depth gradient, tile grid, soft caustic web."""
    img = Image.new("RGB", (w, h))
    px = img.load()
    for y in range(h):
        t = y / max(1, h - 1)
        c = lerp(SHALLOW, DEEP, t ** 0.8)
        for x in range(w):
            px[x, y] = c
    d = ImageDraw.Draw(img, "RGBA")
    tile = max(8, w // 16)
    for x in range(0, w, tile):
        d.line([(x, 0), (x, h)], fill=(255, 255, 255, 18), width=max(1, w // 400))
    for y in range(0, h, tile):
        d.line([(0, y), (w, y)], fill=(255, 255, 255, 18), width=max(1, w // 400))

    # Caustics: wobbly bright polylines, blurred.
    caus = Image.new("L", (w, h), 0)
    cd = ImageDraw.Draw(caus)
    rnd = random.Random(seed)
    for _ in range(int(14 * w / 512) + 6):
        y0 = rnd.uniform(0, h)
        amp = rnd.uniform(0.02, 0.06) * h
        ph = rnd.uniform(0, math.tau)
        k = rnd.uniform(2, 5) * math.tau / w
        pts = [(x, y0 + amp * math.sin(k * x + ph)) for x in range(0, w + 8, 8)]
        cd.line(pts, fill=rnd.randint(50, 110), width=max(2, w // 170))
    caus = caus.filter(ImageFilter.GaussianBlur(max(1, w // 260)))
    img = Image.composite(Image.new("RGB", (w, h), (200, 240, 255)), img, caus.point(lambda v: v // 2))
    return img


def draw_puck(d: ImageDraw.ImageDraw, cx: float, cy: float, r: float) -> None:
    """Puck seen at a slight angle: rim, top face, highlight, soft shadow."""
    d.ellipse([cx - r * 1.05, cy - r * 0.45 + r * 0.35, cx + r * 1.15, cy + r * 0.55 + r * 0.35], fill=(0, 20, 40, 90))
    d.rounded_rectangle([cx - r, cy - r * 0.18, cx + r, cy + r * 0.28], radius=r * 0.2, fill=(14, 15, 18, 255))
    d.ellipse([cx - r, cy - r * 0.55, cx + r, cy + r * 0.15], fill=PUCK + (255,))
    d.ellipse([cx - r * 0.55, cy - r * 0.42, cx + r * 0.25, cy - r * 0.12], fill=(90, 96, 108, 255))


def draw_pusher(d: ImageDraw.ImageDraw, x0: float, y0: float, s: float, angle: float) -> None:
    """The hooked underwater-hockey pusher: straight handle, curved blade, cupped toward the puck."""
    ca, sa = math.cos(angle), math.sin(angle)

    def tr(px, py):
        return (x0 + (px * ca - py * sa) * s, y0 + (px * sa + py * ca) * s)

    handle = [tr(-1.0, -0.07), tr(0.15, -0.07), tr(0.15, 0.07), tr(-1.0, 0.07)]
    d.polygon(handle, fill=WHITE + (255,))
    # Blade: an arc turning back toward the player.
    outer, inner = [], []
    for i in range(13):
        a = math.radians(-10 + i * 8.5)
        outer.append(tr(0.15 + 0.42 * math.sin(a), 0.42 - 0.42 * math.cos(a) - 0.10))
        inner.append(tr(0.15 + 0.30 * math.sin(a), 0.42 - 0.30 * math.cos(a) + 0.02))
    d.polygon(outer + inner[::-1], fill=WHITE + (255,))
    # Glove band in the CMAS-contrast blue.
    d.polygon([tr(-0.75, -0.11), tr(-0.45, -0.11), tr(-0.45, 0.11), tr(-0.75, 0.11)], fill=(30, 110, 255, 255))


def bubbles(d: ImageDraw.ImageDraw, w: int, h: int, n: int, seed: int, area=None) -> None:
    rnd = random.Random(seed)
    x0, y0, x1, y1 = area or (0, 0, w, h)
    for _ in range(n):
        r = rnd.uniform(0.006, 0.02) * w
        x, y = rnd.uniform(x0, x1), rnd.uniform(y0, y1)
        d.ellipse([x - r, y - r, x + r, y + r], outline=(255, 255, 255, 150), width=max(1, int(r / 4)))
        d.ellipse([x - r * 0.45, y - r * 0.55, x - r * 0.05, y - r * 0.15], fill=(255, 255, 255, 120))


def make_icon(size: int = 512) -> Image.Image:
    s = 4  # supersample
    W = size * s
    img = water(W, W)
    d = ImageDraw.Draw(img, "RGBA")
    # Court centre line + centre spot.
    d.line([(0, W * 0.70), (W, W * 0.70)], fill=LINE + (230,), width=int(W * 0.035))
    d.ellipse([W * 0.47, W * 0.67, W * 0.53, W * 0.73], fill=LINE + (255,))
    draw_puck(d, W * 0.60, W * 0.56, W * 0.17)
    draw_pusher(d, W * 0.36, W * 0.40, W * 0.40, math.radians(28))
    bubbles(d, W, W, 6, seed=3, area=(W * 0.1, W * 0.05, W * 0.6, W * 0.3))
    return img.resize((size, size), Image.LANCZOS)


def make_feature(w: int = 1024, h: int = 500) -> Image.Image:
    s = 2
    W, H = w * s, h * s
    img = water(W, H, seed=11)
    d = ImageDraw.Draw(img, "RGBA")
    # Darken the left for the title.
    shade = Image.new("L", (W, H), 0)
    sd = ImageDraw.Draw(shade)
    for x in range(W):
        sd.line([(x, 0), (x, H)], fill=int(150 * max(0.0, 1 - x / (W * 0.62))))
    img = Image.composite(Image.new("RGB", (W, H), DEEP), img, shade)
    d = ImageDraw.Draw(img, "RGBA")
    d.line([(W * 0.55, H * 0.82), (W, H * 0.82)], fill=LINE + (230,), width=int(H * 0.025))
    draw_puck(d, W * 0.86, H * 0.64, H * 0.13)
    draw_pusher(d, W * 0.76, H * 0.50, H * 0.30, math.radians(22))
    bubbles(d, W, H, 10, seed=5, area=(W * 0.66, H * 0.05, W * 0.97, H * 0.32))

    title = font(int(H * 0.15))
    tag = font(int(H * 0.065))
    d.text((W * 0.06, H * 0.30), "Underwater Hockey", font=title, fill=WHITE)
    d.text((W * 0.065, H * 0.52), "Underwater hockey, one breath at a time.", font=tag, fill=(200, 232, 250))
    return img.resize((w, h), Image.LANCZOS)


def cmd_art() -> None:
    PLAY.mkdir(parents=True, exist_ok=True)
    icon = make_icon(512)
    icon.save(PLAY / "icon-512.png", optimize=True)
    make_feature().save(PLAY / "feature-graphic.png", optimize=True)
    big = make_icon(192)
    for folder, px in DENSITIES.items():
        out = RES / folder
        out.mkdir(parents=True, exist_ok=True)
        (big if px == 192 else big.resize((px, px), Image.LANCZOS)).save(out / "icon.png", optimize=True)
    print(f"wrote {PLAY / 'icon-512.png'}")
    print(f"wrote {PLAY / 'feature-graphic.png'}")
    print(f"wrote {len(DENSITIES)} launcher icons under {RES}")


def cmd_shots(src: Path) -> None:
    """Centre-crop to 16:9 and scale to 1920x1080 (Play: 16:9, 320-3840 px, max 2:1)."""
    out = PLAY / "screenshots" / "out"
    out.mkdir(parents=True, exist_ok=True)
    files = sorted(p for p in src.iterdir() if p.suffix.lower() in (".png", ".jpg", ".jpeg"))
    if not files:
        sys.exit(f"no .png/.jpg files in {src}")
    for i, p in enumerate(files[:8], 1):  # Play allows up to 8 phone screenshots
        im = Image.open(p).convert("RGB")
        w, h = im.size
        tw = min(w, int(h * 16 / 9))
        th = int(tw * 9 / 16)
        left, top = (w - tw) // 2, (h - th) // 2
        im = im.crop((left, top, left + tw, top + th)).resize((1920, 1080), Image.LANCZOS)
        dst = out / f"{i:02d}-{p.stem}.png"
        im.save(dst, optimize=True)
        print(f"wrote {dst}")
    if len(files) > 8:
        print(f"note: Play takes 8 phone screenshots; ignored {len(files) - 8} more")


if __name__ == "__main__":
    if len(sys.argv) >= 3 and sys.argv[1] == "shots":
        cmd_shots(Path(sys.argv[2]))
    elif len(sys.argv) == 1 or sys.argv[1] == "art":
        cmd_art()
    else:
        print(__doc__)
        sys.exit(1)
