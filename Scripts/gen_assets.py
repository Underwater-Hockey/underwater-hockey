"""
Generates the raw textures and ambient audio for Underwater Hockey.
Run with plain CPython (numpy + Pillow). Output goes to ../RawAssets.
The Unreal-side Scripts/build_level.py imports everything from there.
"""
import os, math
import numpy as np
from PIL import Image, ImageFilter

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "RawAssets")
os.makedirs(OUT, exist_ok=True)
rng = np.random.default_rng(7)


# ---------------------------------------------------------------- helpers
def save_rgb(arr, name):
    arr = np.clip(arr, 0, 1)
    Image.fromarray((arr * 255).astype(np.uint8), "RGB").save(os.path.join(OUT, name))
    print("wrote", name)


def height_to_normal(h, strength=2.0):
    """h: HxW float 0..1 -> tangent-space normal map (RGB 0..1), tileable."""
    dx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) * strength
    dy = (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) * strength
    nx, ny, nz = -dx, dy, np.ones_like(h)   # UE: green = +Y down convention handled by flip below
    l = np.sqrt(nx * nx + ny * ny + nz * nz)
    n = np.stack([nx / l, ny / l, nz / l], axis=-1)
    return n * 0.5 + 0.5


def tileable_noise(size, octaves=5, persistence=0.55, seed=0):
    r = np.random.default_rng(seed)
    total = np.zeros((size, size), np.float32)
    amp, freq, norm = 1.0, 4, 0.0
    for _ in range(octaves):
        g = r.random((freq, freq)).astype(np.float32)
        img = Image.fromarray((g * 255).astype(np.uint8), "L").resize((size, size), Image.BICUBIC)
        total += (np.asarray(img).astype(np.float32) / 255.0) * amp
        norm += amp
        amp *= persistence
        freq *= 2
    return total / norm


# ---------------------------------------------------------------- pool tile (5cm glass mosaic, 1m per texture)
def make_tile(size=1024, tiles=20, grout_px=3, name="T_PoolTile"):
    t = size // tiles
    base = np.ones((size, size, 3), np.float32)
    height = np.ones((size, size), np.float32)
    for j in range(tiles):
        for i in range(tiles):
            v = 0.86 + rng.random() * 0.14           # per-tile brightness variation
            hue_shift = (rng.random() - 0.5) * 0.06
            col = np.array([v - hue_shift, v, v + hue_shift * 0.5])
            y0, x0 = j * t, i * t
            base[y0:y0 + t, x0:x0 + t] = col
            # subtle glaze gradient across each tile
            gy = np.linspace(-0.03, 0.03, t)[:, None]
            base[y0:y0 + t, x0:x0 + t] += gy
            # grout
            base[y0:y0 + grout_px, x0:x0 + t] = 0.62
            base[y0:y0 + t, x0:x0 + grout_px] = 0.62
            height[y0:y0 + grout_px, x0:x0 + t] = 0.0
            height[y0:y0 + t, x0:x0 + grout_px] = 0.0
    # tiny speckle
    base += (rng.random((size, size, 1)) - 0.5) * 0.02
    save_rgb(base, name + "_D.png")
    hb = np.asarray(Image.fromarray((height * 255).astype(np.uint8), "L").filter(ImageFilter.GaussianBlur(1.0))) / 255.0
    save_rgb(height_to_normal(hb, 1.5), name + "_N.png")


# ---------------------------------------------------------------- deck concrete (2m per texture), with 1m expansion joints
def make_deck(size=1024, name="T_Deck"):
    n = tileable_noise(size, 6, 0.6, seed=3)
    n2 = tileable_noise(size, 3, 0.5, seed=9)
    col = 0.55 + n * 0.25 + (n2 - 0.5) * 0.1
    rgb = np.stack([col * 1.0, col * 0.97, col * 0.92], axis=-1)
    height = n.copy()
    half = size // 2
    for c in (0, half):
        rgb[c:c + 6, :] *= 0.55
        rgb[:, c:c + 6] *= 0.55
        height[c:c + 6, :] = 0.0
        height[:, c:c + 6] = 0.0
    save_rgb(rgb, name + "_D.png")
    save_rgb(height_to_normal(height, 0.8), name + "_N.png")


# ---------------------------------------------------------------- caustics (tileable, 512)
def make_caustics(size=512, name="T_Caustics"):
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32) / size
    acc = np.zeros((size, size), np.float32)
    for k in range(1, 5):
        ph = rng.random(4) * 6.28
        a = np.sin(2 * np.pi * (k * xx + 0.3 * k * yy) + ph[0]) + np.sin(2 * np.pi * (k * yy - 0.7 * xx) + ph[1])
        b = np.sin(2 * np.pi * (1.3 * k * xx - k * yy) + ph[2]) + np.sin(2 * np.pi * (0.5 * xx + 1.7 * k * yy) + ph[3])
        acc += (1.0 - np.abs(a * b) / 4.0) ** 6 / k
    acc = acc / acc.max()
    acc = acc ** 2.2
    save_rgb(np.stack([acc] * 3, -1), name + ".png")


# ---------------------------------------------------------------- grass (4m per texture)
def make_grass(size=1024, name="T_Grass_D"):
    n = tileable_noise(size, 7, 0.65, seed=11)
    n2 = tileable_noise(size, 2, 0.5, seed=12)
    g = 0.18 + n * 0.28 + (n2 - 0.5) * 0.15
    rgb = np.stack([g * 0.55 + 0.02, g, g * 0.28], axis=-1)
    save_rgb(rgb, name + ".png")


# ---------------------------------------------------------------- audio
SR = 44100


def write_wav(path, stereo):
    import wave
    x = np.clip(stereo, -1, 1)
    pcm = (x * 32767).astype(np.int16)
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(pcm.tobytes())
    print("wrote", os.path.basename(path))


def lowpass(x, cutoff, order=2):
    # simple one-pole cascaded IIR (no scipy dependency)
    a = math.exp(-2 * math.pi * cutoff / SR)
    y = x.copy()
    for _ in range(order):
        out = np.empty_like(y)
        acc = 0.0
        for i in range(len(y)):
            acc = a * acc + (1 - a) * y[i]
            out[i] = acc
        y = out
    return y


def lowpass_fast(x, cutoff, order=2):
    # vectorised via FFT (good enough for ambience beds)
    X = np.fft.rfft(x)
    f = np.fft.rfftfreq(len(x), 1 / SR)
    H = 1.0 / np.sqrt(1 + (f / cutoff) ** (2 * order))
    return np.fft.irfft(X * H, n=len(x))


def loopify(x, fade=1.0):
    n = int(SR * fade)
    w = np.linspace(0, 1, n)
    x[:n] = x[:n] * w + x[-n:] * (1 - w)
    return x[:-n]


def make_surface_ambience(seconds=40):
    n = int(SR * seconds)
    t = np.arange(n) / SR
    white = rng.standard_normal(n)
    wind = lowpass_fast(white, 400, 2)
    gust = 0.5 + 0.5 * np.sin(2 * np.pi * 0.05 * t + 1.0) * np.sin(2 * np.pi * 0.013 * t)
    wind = wind / np.abs(wind).max() * (0.10 + 0.12 * gust)
    # water lapping: sparse filtered bursts
    lap = np.zeros(n)
    for _ in range(140):
        s = int(rng.random() * (n - SR))
        d = int(SR * (0.15 + rng.random() * 0.35))
        env = np.exp(-np.linspace(0, 6, d))
        burst = lowpass_fast(rng.standard_normal(d), 1500 + rng.random() * 1500, 1) * env
        lap[s:s + d] += burst * 0.12
    # distant birds: chirps
    birds = np.zeros(n)
    for _ in range(45):
        s = int(rng.random() * (n - SR))
        d = int(SR * (0.08 + rng.random() * 0.12))
        tt = np.arange(d) / SR
        f0 = 2500 + rng.random() * 2500
        chirp = np.sin(2 * np.pi * (f0 * tt + 1500 * tt * tt)) * np.exp(-tt * 30) * 0.05
        birds[s:s + d] += chirp
    left = wind + lap + birds
    right = wind * 0.95 + np.roll(lap, 400) + np.roll(birds, -300)
    st = np.stack([loopify(left), loopify(right)], axis=1)
    st = st / np.abs(st).max() * 0.6
    write_wav(os.path.join(OUT, "S_AmbientSurface.wav"), st)


def make_underwater_ambience(seconds=40):
    n = int(SR * seconds)
    t = np.arange(n) / SR
    brown = np.cumsum(rng.standard_normal(n))
    brown = brown - lowpass_fast(brown, 2, 1)
    rumble = lowpass_fast(brown, 180, 3)
    rumble = rumble / np.abs(rumble).max()
    swell = 0.6 + 0.4 * np.sin(2 * np.pi * 0.08 * t)
    rumble *= 0.25 * swell
    hiss = lowpass_fast(rng.standard_normal(n), 600, 2)
    hiss = hiss / np.abs(hiss).max() * 0.05
    bubbles = np.zeros(n)
    for _ in range(110):
        s = int(rng.random() * (n - SR))
        d = int(SR * (0.04 + rng.random() * 0.08))
        tt = np.arange(d) / SR
        f0 = 600 + rng.random() * 1200
        b = np.sin(2 * np.pi * (f0 * tt + 4000 * tt * tt)) * np.exp(-tt * 45) * 0.08
        bubbles[s:s + d] += b
    left = rumble + hiss + bubbles
    right = rumble * 0.97 + np.roll(hiss, 700) + np.roll(bubbles, 500)
    st = np.stack([loopify(left), loopify(right)], axis=1)
    st = st / np.abs(st).max() * 0.7
    write_wav(os.path.join(OUT, "S_AmbientUnderwater.wav"), st)


# ---------------------------------------------------------------- water surface ripples (tileable normal map, ~2m per texture)
def make_water_normal(size=512, name="T_Water_N"):
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32) / size
    h = np.zeros((size, size), np.float32)
    r = np.random.default_rng(11)
    for k in range(12):
        # integer wave numbers keep the sum periodic -> seamless tiling
        kx, ky = int(r.integers(1, 7)) * (1 if r.random() < 0.5 else -1), int(r.integers(1, 7)) * (1 if r.random() < 0.5 else -1)
        amp = 1.0 / (abs(kx) + abs(ky))
        h += amp * np.sin(2 * np.pi * (kx * xx + ky * yy) + r.random() * 6.28)
    h += 0.6 * (tileable_noise(size, octaves=4, persistence=0.5, seed=5) - 0.5)
    h = (h - h.min()) / (h.max() - h.min())
    save_rgb(height_to_normal(h, 1.2), name + ".png")


if __name__ == "__main__":
    make_tile()
    make_deck()
    make_caustics()
    make_grass()
    make_water_normal()
    make_surface_ambience()
    make_underwater_ambience()
    print("done ->", os.path.abspath(OUT))
