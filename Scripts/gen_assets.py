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
        pad = 2
        gp = np.pad(g, pad, mode="wrap")
        scale = max(1, size // freq)
        big = (freq + 2 * pad) * scale
        img = Image.fromarray((gp * 255).astype(np.uint8), "L").resize((big, big), Image.BICUBIC)
        arr = np.asarray(img).astype(np.float32) / 255.0
        off = pad * scale
        crop = arr[off:off + size, off:off + size]
        if crop.shape != (size, size):
            crop = np.asarray(Image.fromarray((crop * 255).astype(np.uint8), "L").resize((size, size), Image.BICUBIC), np.float32) / 255.0
        total += crop * amp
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
    # Physically-inspired periodic refracted-ray caustic network:
    # refract a dense 2x-supersampled grid of sun rays through an isotropic periodic FFT wave surface
    # and bilinear-splat irradiance onto the pool floor. 100% seamless tiling, real cellular filaments + cusps.
    r = np.random.default_rng(29)
    sim = size * 2
    fx = np.fft.fftfreq(sim) * sim
    fy = np.fft.fftfreq(sim) * sim
    kx, ky = np.meshgrid(fx, fy)
    k = np.sqrt(kx * kx + ky * ky)
    spec = np.zeros((sim, sim), np.complex64)
    mask = (k >= 3.0) & (k <= 22.0)
    amp = np.zeros_like(k, dtype=np.float32)
    amp[mask] = (k[mask] ** -1.65) * np.exp(-((k[mask] / 14.0) ** 2))
    phase = r.uniform(0.0, 2.0 * np.pi, size=(sim, sim)).astype(np.float32)
    spec[mask] = amp[mask] * np.exp(1j * phase[mask])
    h = np.fft.ifft2(spec).real.astype(np.float32)
    h = (h - h.mean()) / max(1e-6, float(h.std()))

    # Periodic surface slopes (refraction deflection proportional to gradient)
    gx = 0.5 * (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1))
    gy = 0.5 * (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0))
    # Normalize slope RMS so focal depth D is predictable and produces crisp caustics without over-folding
    g_rms = float(np.sqrt(np.mean(gx * gx + gy * gy))) + 1e-6
    focal = 10.5 * (size / 512.0) / g_rms

    yy, xx = np.mgrid[0:sim, 0:sim].astype(np.float32)
    px = (xx * (size / float(sim)) + gx * focal) % size
    py = (yy * (size / float(sim)) + gy * focal) % size

    x0 = np.floor(px).astype(np.int32)
    y0 = np.floor(py).astype(np.int32)
    tx = px - x0
    ty = py - y0
    x1 = (x0 + 1) % size
    y1 = (y0 + 1) % size

    acc = np.zeros((size, size), np.float32)
    np.add.at(acc, (y0, x0), (1.0 - tx) * (1.0 - ty))
    np.add.at(acc, (y0, x1), tx * (1.0 - ty))
    np.add.at(acc, (y1, x0), (1.0 - tx) * ty)
    np.add.at(acc, (y1, x1), tx * ty)

    # Mean irradiance is (sim/size)^2 = 4.0; normalize relative to mean and compress specular cusps cleanly
    acc = acc / max(1e-6, float(acc.mean()))
    # Map irradiance: dark cells < 0.7 -> near 0, bright filaments 1.2..4.5 -> 0.3..1.0
    acc = np.clip((acc - 0.55) / 3.2, 0.0, 1.0) ** 1.15
    # Subtle 1px periodic gaussian soften to remove single-pixel splat aliasing
    pad = 3
    ap = np.pad(acc, pad, mode="wrap")
    ap = np.asarray(Image.fromarray((ap * 255).astype(np.uint8), "L").filter(ImageFilter.GaussianBlur(0.8)), np.float32) / 255.0
    acc = ap[pad:pad + size, pad:pad + size]
    acc = acc / max(1e-6, float(acc.max()))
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
    # Isotropic periodic capillary-gravity wave spectrum via 2D FFT (100% seamless tiling).
    r = np.random.default_rng(17)
    fx = np.fft.fftfreq(size) * size
    fy = np.fft.fftfreq(size) * size
    kx, ky = np.meshgrid(fx, fy)
    k = np.sqrt(kx * kx + ky * ky)
    spec = np.zeros((size, size), np.complex64)
    mask = (k >= 2.0) & (k <= 42.0)
    # Power-law roll-off with gentle high-frequency damping for smooth organic pool facets
    amp = np.zeros_like(k, dtype=np.float32)
    amp[mask] = (k[mask] ** -2.05) * np.exp(-((k[mask] / 32.0) ** 2))
    phase = r.uniform(0.0, 2.0 * np.pi, size=(size, size)).astype(np.float32)
    gauss = r.standard_normal(size=(size, size)).astype(np.float32)
    spec[mask] = amp[mask] * (0.65 + 0.35 * gauss[mask]) * np.exp(1j * phase[mask])
    h = np.fft.ifft2(spec).real.astype(np.float32)
    h = (h - h.min()) / max(1e-6, float(h.max() - h.min()))
    save_rgb(height_to_normal(h, 2.4), name + ".png")


# ---------------------------------------------------------------- fair-weather clouds (tileable density map)
def make_clouds(size=512, name="T_Clouds"):
    # A seamless density field for the phone sky's flat cloud layer (the mobile renderer does not
    # draw the level's volumetric clouds). Periodic power-law noise from a 2D FFT, so it tiles
    # exactly; the sky material thresholds it into separate cumulus patches and samples it at two
    # scales, so one small greyscale texture is enough.
    r = np.random.default_rng(41)
    fx = np.fft.fftfreq(size) * size
    fy = np.fft.fftfreq(size) * size
    kx, ky = np.meshgrid(fx, fy)
    k = np.sqrt(kx * kx + ky * ky)
    spec = np.zeros((size, size), np.complex64)
    mask = (k >= 2.0) & (k <= 96.0)
    amp = np.zeros_like(k, dtype=np.float32)
    amp[mask] = k[mask] ** -1.75
    phase = r.uniform(0.0, 2.0 * np.pi, size=(size, size)).astype(np.float32)
    spec[mask] = amp[mask] * np.exp(1j * phase[mask])
    h = np.fft.ifft2(spec).real.astype(np.float32)
    lo, hi = np.percentile(h, 1.0), np.percentile(h, 99.0)
    h = np.clip((h - lo) / max(1e-6, float(hi - lo)), 0.0, 1.0)
    save_rgb(np.stack([h] * 3, -1), name + ".png")


if __name__ == "__main__":
    make_tile()
    make_deck()
    make_caustics()
    make_grass()
    make_water_normal()
    make_clouds()
    make_surface_ambience()
    make_underwater_ambience()
    print("done ->", os.path.abspath(OUT))
