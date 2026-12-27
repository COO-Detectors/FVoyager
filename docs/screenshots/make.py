#!/usr/bin/env python3
"""Make the manual's screenshots, docs/images/*.png, from the viewer itself:

    cmake --build build/linux-release --target fvoyager_screenshots
    .venv/bin/python docs/screenshots/make.py [--build build/linux-release] [name ...]

Without names it makes them all. Each picture is taken in a viewer of its own,
with empty settings and no display (Qt's "offscreen" platform), showing data
made up here. It needs the fvoyager Python package and the viewer built with
the plugin above. Look at the pictures before committing them.
"""

import argparse
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
IMAGES = ROOT / "docs" / "images"
sys.path.insert(0, str(ROOT / "python" / "src"))

import fvoyager as fv  # noqa: E402

# --- made-up data -----------------------------------------------------------

def stars(shape, n, rng, peak=3000.0, width=2.2):
    """A field of round stars, most of them faint."""
    image = np.zeros(shape)
    for _ in range(n):
        y, x = rng.uniform(0, shape[0]), rng.uniform(0, shape[1])
        y0, x0 = max(int(y) - 12, 0), max(int(x) - 12, 0)
        part = image[y0:y0 + 25, x0:x0 + 25]
        yy, xx = np.mgrid[y0:y0 + part.shape[0], x0:x0 + part.shape[1]]
        part += peak * rng.pareto(1.3) * 0.12 * np.exp(-((xx - x) ** 2 + (yy - y) ** 2) / (2 * width ** 2))
    return image


def sky(rng, shape=(700, 900)):
    yy, xx = np.mgrid[:shape[0], :shape[1]]
    r = np.hypot((xx - 520) / 1.8, (yy - 390) + 0.35 * (xx - 520))
    galaxy = 2600 * np.exp(-r / 24)
    return (300 + stars(shape, 260, rng) + galaxy + rng.normal(0, 9, shape)).astype("f4")


def header(cards):
    def card(key, value):
        if isinstance(value, str):
            text = f"'{value:<8}'"
        else:
            text = f"{'T' if value is True else 'F' if value is False else value:>20}"
        return f"{key:<8}= {text}".ljust(80)
    text = "".join(card(k, v) for k, v in cards) + "END".ljust(80)
    return text.ljust(-(-len(text) // 2880) * 2880).encode()


def write_detector(path, rng, width=256, height=420, prescan=16, overscan=40):
    """One detector read out through four amplifiers, with an HDU each."""
    scene = 900 + 0.5 * stars((2 * height, 2 * width), 90, rng)
    yy, xx = np.mgrid[:2 * height, :2 * width]
    scene += 500 * np.exp(-(((xx - width) / 260) ** 2 + ((yy - height) / 420) ** 2))
    out = header([("SIMPLE", True), ("BITPIX", 8), ("NAXIS", 0), ("EXTEND", True), ("INSTRUME", "DEMO")])
    for i, (bias, right, top) in enumerate([(1000, 0, 0), (1030, 1, 0), (1055, 0, 1), (980, 1, 1)], start=1):
        part = scene[top * height:(top + 1) * height, right * width:(right + 1) * width]
        drift = 25 * np.linspace(0, 1, height)[:, None] ** 2
        full = np.full((height, prescan + width + overscan), float(bias)) + drift
        first = overscan if right else prescan
        full[:, first:first + width] += part
        pixels = np.round(full + rng.normal(0, 4, full.shape)).clip(0, 65535)
        total = full.shape[1]
        over = (1, overscan) if right else (total - overscan + 1, total)
        x0, y0 = right * width + 1, top * height + 1
        data = (pixels - 32768).astype(">i2").tobytes()
        out += header([
            ("XTENSION", "IMAGE"), ("BITPIX", 16), ("NAXIS", 2), ("NAXIS1", total), ("NAXIS2", height),
            ("PCOUNT", 0), ("GCOUNT", 1), ("BZERO", 32768), ("BSCALE", 1), ("EXTNAME", f"AMP{i}"),
            ("DATASEC", f"[{first + 1}:{first + width},1:{height}]"), ("BIASSEC", f"[{over[0]}:{over[1]},1:{height}]"),
            ("DETSEC", f"[{x0}:{x0 + width - 1},{y0}:{y0 + height - 1}]"), ("GAIN", 1.5 + 0.02 * i)])
        out += data + bytes(-len(data) % 2880)
    path.write_bytes(out)


def flat(rng, shape=(512, 512)):
    """A flat field whose neighbouring pixels are alike, with a faint pattern."""
    noise = rng.normal(0, 30, shape)
    noise = 0.7 * noise + 0.2 * np.roll(noise, 1, 0) + 0.12 * np.roll(noise, 1, 1)
    return (20000 + noise + 5 * np.sin(2 * np.pi * np.arange(shape[1]) / 11)).astype("f4")


# --- the pictures -----------------------------------------------------------

class Window:
    """A viewer to be worked: `v` is its Python API, the rest is the plugin's."""

    def __init__(self, v, folder):
        self.v, self.folder = v, folder
        self.rng = np.random.default_rng(7)

    def do(self, method, wait=0.3, **params):
        self.v.call_plugin("screenshots", method, **params)
        time.sleep(wait)

    def detector(self):
        path = self.folder / "detector.fits"
        write_detector(path, self.rng)
        target = self.v.open_file(str(path))
        time.sleep(0.8)
        return target

    def mosaic(self):
        """The detector's four amplifiers together, without their sections."""
        self.detector().set_display(colormap="viridis")
        self.do("menu", path="Image/Show All HDUs as Mosaic", checked=True, wait=0.8)
        self.do("dock", name="regionDock", size=250)
        for section in ("DATASEC", "BIASSEC"):
            self.do("press", **{"in": "regionDock"}, text=section, checked=False)

    def fit(self):
        self.do("menu", path="View/Zoom to Fit")

    def draw(self, tool, start, end):
        self.do("menu", path=tool, checked=True)
        self.do("drag", **{"from": start, "to": end})


def window(w):
    w.v.show(sky(w.rng), "sky").set_display(colormap="inferno", stretch="asinh")
    w.detector()
    w.v.show_in("1", "sky")
    w.do("dock", name="targetDock", size=190)
    return "window"


def levels(w):
    w.do("resize", width=1000, height=640)
    w.v.show(sky(w.rng), "sky").set_display(colormap="viridis", stretch="asinh")
    time.sleep(0.5)
    return "fv::ui::HistogramLUTWidget"


def mosaic(w):
    w.mosaic()
    w.do("press", **{"in": "regionDock"}, text="Layers", checked=True)
    w.do("dock", name="layerDock", size=290)
    return "window"


def rois(w):
    t = w.v.show(sky(w.rng), "sky")
    t.set_display(stretch="asinh")
    t.set_roi(fv.Region.ellipse("galaxy", 520, 390, 130, 60, angle=-32, source="roi", color=(255, 170, 0, 255)))
    t.add_roi(90, 210, 80, 180, "sky", color=(0, 200, 255, 255))
    t.add_roi(700, 800, 560, 660, "corner", color=(120, 255, 120, 255))
    w.do("dock", name="roiDock", size=140)
    w.fit()
    return "window"


def cut_lines(w):
    w.mosaic()
    w.do("dock", name="layerDock", close=True)
    w.do("dock", name="cutLineDock", size=290)
    w.fit()
    w.draw("Tools/Draw Cut Line", [20, 210], [240, 210])
    w.do("press", **{"in": "cutLineDock"}, text="Every layer", checked=True)
    w.do("press", **{"in": "cutLineDock"}, text="Colour by layer", checked=True, wait=0.6)
    return "window"


def histogram(w):
    t = w.v.show(sky(w.rng), "sky")
    t.set_display(stretch="asinh")
    t.add_roi(90, 210, 80, 180, "sky", color=(0, 200, 255, 255))
    t.add_roi(330, 400, 420, 490, "halo", color=(255, 170, 0, 255))
    w.do("dock", name="histogramDock", size=310)
    w.v.histogram(source="sky", density=True, low=260, high=420, bin_width=2, log=False)
    w.v.histogram(source="halo")
    w.do("press", **{"in": "histogramDock"}, text="Whole image", checked=False, column=1, wait=0.6)
    w.fit()
    return "window"


def fft(w):
    w.v.show(flat(w.rng), "flat")
    w.do("dock", name="targetDock", close=True)
    w.do("resize", width=1000, height=820)
    w.do("dock", name="fftDock", size=460)
    w.v.psd(method="welch", segment=128)
    time.sleep(0.8)
    return "fftDock"


def overscan(w):
    w.mosaic()
    w.do("dock", name="overscanDock", size=330)
    w.v.show_overscan(method="polynomial", order=2)
    time.sleep(0.8)
    return "overscanDock"


def views(w):
    w.do("resize", width=1000, height=560)
    w.v.show(sky(w.rng), "sky").set_display(colormap="inferno", stretch="asinh")
    w.mosaic()
    w.v.show_in("1", "sky")
    w.v.new_view("detector")
    w.v.arrange("tiled", "row")
    w.do("dock", name="targetDock", close=True)
    w.do("menu", path="View/Panels/Collapse All Panels", wait=0.8)
    w.fit()
    w.do("menu", path="Window/Next View")
    w.fit()
    return "window"


def image_math(w):
    base = flat(w.rng)
    w.v.show(base, "flat1")
    w.v.show(base + w.rng.normal(0, 40, base.shape).astype("f4"), "flat2")
    w.do("dock", name="imageMathDock", size=250)
    w.do("type", **{"in": "imageMathDock"}, text="(flat1 - flat2) / median(flat1)", wait=0.8)
    return "imageMathDock"


PICTURES = {f.__name__.replace("_", "-"): f for f in (
    window, levels, mosaic, rois, cut_lines, histogram, fft, overscan, views, image_math)}


def take(name, build):
    with tempfile.TemporaryDirectory(prefix="fvoyager-shot-") as folder:
        folder = Path(folder)
        env = {k: v for k, v in os.environ.items() if not k.startswith(("FVOYAGER_", "FV_"))}
        env.update({f"XDG_{k}_HOME": str(folder / k.lower()) for k in ("CONFIG", "DATA", "CACHE")})
        runtime = folder / "run"
        runtime.mkdir(mode=0o700)
        env.update(QT_QPA_PLATFORM="offscreen", XDG_RUNTIME_DIR=str(runtime), LC_ALL="C.UTF-8",
                   FV_PLUGIN_PATH=str(build / "screenshots"), FVOYAGER_REPORTS_SEND="no",
                   FVOYAGER_PANELS_START_FOLDED="false")
        viewer = subprocess.Popen([build / "bin" / "fvoyager", "--new-window", "--name", "demo"], env=env,
                                  stderr=subprocess.PIPE, text=True)
        os.environ["XDG_RUNTIME_DIR"] = str(runtime)   # where connect() looks
        try:
            for attempt in range(50):
                try:
                    v = fv.connect("demo")
                    break
                except Exception:
                    if attempt == 49 or viewer.poll() is not None:
                        raise
                    time.sleep(0.2)
            w = Window(v, folder)
            w.do("resize", width=1000, height=680)
            what = PICTURES[name](w)
            time.sleep(0.4)
            w.do("grab", what=what, file=str(IMAGES / f"{name}.png"))
        finally:
            viewer.terminate()
            errors = viewer.communicate(timeout=10)[1]
        if errors.strip():
            print(f"{name}: the viewer said: {errors.strip()[:500]}", file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=ROOT / "build" / "linux-release")
    parser.add_argument("names", nargs="*", metavar="name", help="of " + ", ".join(PICTURES))
    options = parser.parse_args()
    unknown = [n for n in options.names if n not in PICTURES]
    if unknown:
        parser.error(f"no picture {unknown[0]!r}; there are {', '.join(PICTURES)}")
    IMAGES.mkdir(exist_ok=True)
    failed = 0
    for name in options.names or PICTURES:
        try:
            take(name, options.build.resolve())
            print(f"{name}.png  {(IMAGES / f'{name}.png').stat().st_size // 1024} kB")
        except Exception as e:  # the others are still worth having
            print(f"{name}: {type(e).__name__}: {e}", file=sys.stderr)
            failed = 1
    return failed


if __name__ == "__main__":
    sys.exit(main())
