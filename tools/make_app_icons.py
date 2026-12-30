#!/usr/bin/env python3
"""Render shipped icon assets from SVG and the official ReliefOS logo.

Regeneration needs CairoSVG and Pillow. The Arch packages install the checked-in
assets and do not run this tool.

To refresh the checked-in artwork from the repository root, run
``python3 tools/make_app_icons.py --out-dir resources/build-art/app-icons
--theme-dir resources/build-art/app-icons/hicolor``.
"""
from __future__ import annotations

import argparse
from io import BytesIO
import math
from pathlib import Path
import shutil
import struct
import zlib


ROOT = Path(__file__).resolve().parents[1]
SCALABLE = 'scalable/apps'
THEME = ROOT / 'resources/build-art/app-icons/hicolor'
SOURCES = THEME / SCALABLE
ICON_APPS = tuple(line.strip() for line in (ROOT / 'configs/app-icons.list').read_text().splitlines()
                  if line.strip() and not line.startswith('#'))
SIZES = (16, 32, 48, 64, 128, 256)
BMP_SIZE = 32
FILE_ITEMS = ("folder", "document", "image", "media", "archive", "shortcut", "device")


def rgba(r, g, b, a=255):
    return r, g, b, a


TRANSPARENT = rgba(0, 0, 0, 0)


class VectorIcon:
    """Rasterize layered 64-unit paths and average premultiplied samples at each size."""
    def __init__(self, size):
        self.size = size
        self.samples = size * 3
        self.rows = [[TRANSPARENT] * self.samples for _ in range(self.samples)]

    def path(self, color, points):
        scale = self.samples / 64
        points = [(x * scale, y * scale) for x, y in points]
        edges = list(zip(points, points[1:] + points[:1]))
        for row in range(max(0, int(min(y for x, y in points))),
                         min(self.samples, int(max(y for x, y in points)) + 1)):
            y = row + 0.5
            cuts = sorted(a + (b - a) * (y - top) / (bottom - top)
                          for (a, top), (b, bottom) in edges
                          if min(top, bottom) <= y < max(top, bottom))
            for left, right in zip(cuts[::2], cuts[1::2]):
                start = max(0, math.ceil(left - 0.5))
                end = min(self.samples, math.ceil(right - 0.5))
                if end > start:
                    self.rows[row][start:end] = [color] * (end - start)

    def box(self, color, x, y, w, h, r):
        points = []
        for cx, cy, start in ((x+w-r, y+r, -90), (x+w-r, y+h-r, 0),
                              (x+r, y+h-r, 90), (x+r, y+r, 180)):
            for angle in range(start, start+91, 10):
                theta = math.radians(angle)
                points.append((cx + r * math.cos(theta), cy + r * math.sin(theta)))
        self.path(color, points)

    def pixels(self):
        result = []
        for y in range(0, self.samples, 3):
            row = []
            for x in range(0, self.samples, 3):
                opaque = [pixel for line in self.rows[y:y+3]
                          for pixel in line[x:x+3] if pixel[3]]
                n = len(opaque)
                row.append(tuple(sum(pixel[i] for pixel in opaque) // n for i in range(3))
                           + (round(255 * n / 9),) if n else TRANSPARENT)
            result.append(row)
        return result


def render_brand_logo(size):
    # Regeneration uses Pillow. Builds package the checked-in images.
    from PIL import Image

    logo_path = Path(__file__).resolve().parents[1] / "logo.png"
    resampling = getattr(Image, "Resampling", Image)
    with Image.open(logo_path) as source:
        logo = source.convert("RGBA")
    logo = logo.crop(logo.getchannel("A").getbbox())
    inset_size = round(size * 0.87)
    logo.thumbnail((inset_size, inset_size), resampling.LANCZOS)
    canvas = Image.new("RGBA", (size, size))
    canvas.paste(logo, ((size - logo.width) // 2, (size - logo.height) // 2))
    pixels = list(canvas.getdata())
    return [pixels[i:i+size] for i in range(0, len(pixels), size)]


def render_app(name, size):
    if name == 'reliefhello':
        return render_brand_logo(size)

    from cairosvg import svg2png
    from PIL import Image

    # Render each target independently so small features are sampled at the
    # final size and larger images don't magnify the small raster grid.
    source = SOURCES / f'reliefos-{name}.svg'
    png = svg2png(bytestring=source.read_bytes(), output_width=size, output_height=size)
    with Image.open(BytesIO(png)) as source_image:
        pixels = list(source_image.convert('RGBA').getdata())
    return [pixels[y:y+size] for y in range(0, len(pixels), size)]


def render_file_item(name, size):
    art = VectorIcon(size)
    navy, steel = rgba(20, 48, 79), rgba(50, 96, 147)
    ice, electric, mint = rgba(234, 246, 255), rgba(41, 150, 236), rgba(97, 230, 188)
    path, box = art.path, art.box

    if name == "folder":
        box(rgba(147, 89, 26), 4, 12, 56, 43, 8)
        box(rgba(231, 159, 49), 5, 9, 25, 20, 6)
        box(rgba(236, 161, 51), 5, 16, 53, 36, 6)
        box(rgba(251, 195, 80), 5, 22, 54, 32, 7)
        box(rgba(255, 220, 134), 9, 24, 46, 5, 2)
    elif name == "device":
        box(steel, 5, 14, 54, 36, 8)
        box(navy, 5, 34, 54, 16, 7)
        box(mint, 45, 39, 8, 5, 2)
    else:
        path(steel, [(13,5),(38,5),(53,20),(53,59),(12,59),(9,55),(9,9)])
        path(ice, [(14,8),(36,8),(36,22),(50,22),(50,55),(13,55),(13,10)])
        path(electric, [(40,10),(49,19),(40,19)])
        if name == "image":
            box(rgba(87, 190, 134), 18, 27, 28, 22, 3)
            path(ice, [(20,45),(29,33),(35,41),(39,37),(44,45)])
        elif name == "media":
            path(rgba(115, 74, 190), [(23,27),(44,37),(23,49)])
        elif name == "archive":
            box(rgba(190, 116, 33), 26, 23, 11, 24, 2)
            for y in range(24, 40, 5):
                box(ice, 29, y, 4, 3, 1)
        elif name == "shortcut":
            path(electric, [(17,46),(17,39),(34,29),(27,29),(27,24),(44,24),
                            (44,41),(39,41),(39,32)])
        else:
            for y, width in ((28, 24), (36, 24), (44, 17)):
                box(steel, 19, y, width, 3, 1)
    return art.pixels()


def write_bmp(path: Path, pixels: list[list[tuple[int, int, int, int]]]) -> None:
    image_size = BMP_SIZE * BMP_SIZE * 4
    pixel_offset = 14 + 40
    file_size = pixel_offset + image_size
    header = struct.pack("<2sIHHI", b"BM", file_size, 0, 0, pixel_offset)
    dib = struct.pack("<IiiHHIIiiII", 40, BMP_SIZE, -BMP_SIZE, 1, 32, 0,
                      image_size, 2835, 2835, 0, 0)
    data = bytearray()
    for row in pixels:
        for r, g, b, a in row:
            data.extend((b, g, r, a))
    path.write_bytes(header + dib + data)


def write_png(path: Path, pixels: list[list[tuple[int, int, int, int]]]) -> None:
    """Write an unfiltered RGBA PNG, independent of renderer metadata."""
    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))
    raw = bytearray()
    for row in pixels:
        raw.append(0)
        for pixel in row:
            raw.extend(pixel)
    size = len(pixels)
    header = struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0)
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) +
                     chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate ReliefOS application and file manager icons")
    parser.add_argument("--out-dir", required=True)
    parser.add_argument("--apps", nargs="+", choices=ICON_APPS)
    parser.add_argument("--theme-dir", help="hicolor output directory (optional)")
    parser.add_argument("--file-items", help="file manager row icon output directory")
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    apps = args.apps or ICON_APPS
    theme = Path(args.theme_dir) if args.theme_dir else None
    for name in apps:
        pixels = render_app(name, BMP_SIZE)
        write_bmp(out_dir / f'{name}.bmp', pixels)
        if theme is not None:
            for size in SIZES:
                directory = theme / f'{size}x{size}' / 'apps'
                directory.mkdir(parents=True, exist_ok=True)
                write_png(directory / f'reliefos-{name}.png', pixels if size == BMP_SIZE else render_app(name, size))
            if name != 'reliefhello':
                source = SOURCES / f'reliefos-{name}.svg'
                target = theme / SCALABLE / source.name
                if target.resolve() != source:
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(source, target)
    if args.file_items:
        directory = Path(args.file_items)
        directory.mkdir(parents=True, exist_ok=True)
        for name in FILE_ITEMS:
            write_png(directory / f'{name}.png', render_file_item(name, 18))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
