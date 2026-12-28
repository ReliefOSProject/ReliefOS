#!/usr/bin/env python3
from __future__ import annotations

import argparse
import math
import struct
import zlib
from pathlib import Path


SIZE = 16
BMP_SIZE = 32
ICON_APPS = tuple(line.strip() for line in
                  (Path(__file__).resolve().parents[1] / 'configs/app-icons.list').read_text().splitlines()
                  if line.strip() and not line.startswith('#'))
FONT3 = {
    "A": ["111", "101", "111", "101", "101"],
    "C": ["111", "100", "100", "100", "111"],
    "D": ["110", "101", "101", "101", "110"],
    "E": ["111", "100", "111", "100", "111"],
    "G": ["111", "100", "101", "101", "111"],
    "I": ["111", "010", "010", "010", "111"],
    "M": ["101", "111", "111", "101", "101"],
    "O": ["111", "101", "101", "101", "111"],
    "S": ["111", "100", "111", "001", "111"],
    "T": ["111", "010", "010", "010", "010"],
    "U": ["101", "101", "101", "101", "111"],
    "$": ["111", "110", "111", "011", "111"],
    "!": ["010", "010", "010", "000", "010"],
}


def rgba(r: int, g: int, b: int, a: int = 255) -> tuple[int, int, int, int]:
    return (r, g, b, a)


TRANSPARENT = rgba(0, 0, 0, 0)
BLACK = rgba(24, 24, 24)
WHITE = rgba(255, 255, 255)
DARK = rgba(68, 68, 76)
MID = rgba(128, 132, 140)
LIGHT = rgba(214, 218, 224)
BLUE = rgba(42, 104, 198)
CYAN = rgba(36, 170, 190)
GREEN = rgba(48, 166, 92)
YELLOW = rgba(246, 196, 65)
ORANGE = rgba(224, 122, 54)
RED = rgba(210, 70, 70)
PURPLE = rgba(126, 92, 180)


def blank() -> list[list[tuple[int, int, int, int]]]:
    return [[TRANSPARENT for _ in range(SIZE)] for _ in range(SIZE)]


def put(c: list[list[tuple[int, int, int, int]]], x: int, y: int,
        color: tuple[int, int, int, int]) -> None:
    if 0 <= x < SIZE and 0 <= y < SIZE:
        c[y][x] = color


def fill(c: list[list[tuple[int, int, int, int]]], x: int, y: int,
         w: int, h: int, color: tuple[int, int, int, int]) -> None:
    for yy in range(y, y + h):
        for xx in range(x, x + w):
            put(c, xx, yy, color)


def rect(c: list[list[tuple[int, int, int, int]]], x: int, y: int,
         w: int, h: int, color: tuple[int, int, int, int]) -> None:
    fill(c, x, y, w, 1, color)
    fill(c, x, y + h - 1, w, 1, color)
    fill(c, x, y, 1, h, color)
    fill(c, x + w - 1, y, 1, h, color)


def text3(c: list[list[tuple[int, int, int, int]]], x: int, y: int,
          text: str, color: tuple[int, int, int, int]) -> None:
    cx = x
    for ch in text:
        glyph = FONT3.get(ch)
        if not glyph:
            cx += 4
            continue
        for yy, row in enumerate(glyph):
            for xx, bit in enumerate(row):
                if bit == "1":
                    put(c, cx + xx, y + yy, color)
        cx += 4


def line(c: list[list[tuple[int, int, int, int]]], x0: int, y0: int,
         x1: int, y1: int, color: tuple[int, int, int, int]) -> None:
    dx = abs(x1 - x0)
    sx = 1 if x0 < x1 else -1
    dy = -abs(y1 - y0)
    sy = 1 if y0 < y1 else -1
    err = dx + dy
    while True:
        put(c, x0, y0, color)
        if x0 == x1 and y0 == y1:
            break
        e2 = 2 * err
        if e2 >= dy:
            err += dy
            x0 += sx
        if e2 <= dx:
            err += dx
            y0 += sy


def draw_document(c: list[list[tuple[int, int, int, int]]],
                  accent: tuple[int, int, int, int]) -> None:
    fill(c, 4, 2, 9, 12, WHITE)
    rect(c, 4, 2, 9, 12, DARK)
    fill(c, 10, 2, 3, 3, LIGHT)
    line(c, 10, 2, 12, 4, MID)
    fill(c, 6, 6, 5, 1, accent)
    fill(c, 6, 8, 5, 1, MID)
    fill(c, 6, 10, 4, 1, MID)


def icon_fileman(c: list[list[tuple[int, int, int, int]]]) -> None:
    fill(c, 2, 5, 12, 8, YELLOW)
    fill(c, 3, 3, 5, 3, rgba(255, 224, 128))
    fill(c, 2, 6, 12, 1, rgba(255, 238, 150))
    rect(c, 2, 5, 12, 8, rgba(150, 104, 28))


def icon_taskmgr(c: list[list[tuple[int, int, int, int]]]) -> None:
    fill(c, 2, 3, 12, 10, WHITE)
    rect(c, 2, 3, 12, 10, DARK)
    fill(c, 3, 4, 10, 1, BLUE)
    fill(c, 4, 10, 2, 2, GREEN)
    fill(c, 7, 7, 2, 5, GREEN)
    fill(c, 10, 5, 2, 7, GREEN)


def icon_settings(c: list[list[tuple[int, int, int, int]]]) -> None:
    fill(c, 7, 2, 2, 12, MID)
    fill(c, 2, 7, 12, 2, MID)
    fill(c, 4, 4, 8, 8, LIGHT)
    rect(c, 4, 4, 8, 8, DARK)
    fill(c, 6, 6, 4, 4, BLUE)
    fill(c, 7, 7, 2, 2, WHITE)


def icon_calc(c: list[list[tuple[int, int, int, int]]]) -> None:
    fill(c, 3, 2, 10, 12, MID)
    rect(c, 3, 2, 10, 12, DARK)
    fill(c, 4, 3, 8, 3, rgba(198, 232, 240))
    for yy in range(2):
        for xx in range(3):
            fill(c, 4 + xx * 3, 8 + yy * 3, 2, 2, WHITE)


def icon_minesweeper(c: list[list[tuple[int, int, int, int]]]) -> None:
    fill(c, 6, 3, 4, 10, BLACK)
    fill(c, 3, 6, 10, 4, BLACK)
    fill(c, 4, 4, 8, 8, BLACK)
    put(c, 6, 6, WHITE)
    put(c, 11, 4, RED)


def icon_osver(c: list[list[tuple[int, int, int, int]]]) -> None:
    fill(c, 4, 3, 8, 10, BLUE)
    rect(c, 4, 3, 8, 10, DARK)
    text3(c, 6, 6, "I", WHITE)


def icon_network(c: list[list[tuple[int, int, int, int]]]) -> None:
    fill(c, 2, 3, 12, 10, WHITE)
    rect(c, 2, 3, 12, 10, DARK)
    fill(c, 3, 4, 10, 2, BLUE)
    fill(c, 4, 8, 2, 2, GREEN)
    fill(c, 10, 8, 2, 2, GREEN)
    line(c, 6, 9, 8, 7, CYAN)
    line(c, 8, 7, 10, 9, CYAN)
    put(c, 8, 11, ORANGE)
    put(c, 7, 12, ORANGE)
    put(c, 9, 12, ORANGE)


def icon_services(c: list[list[tuple[int, int, int, int]]]) -> None:
    fill(c, 3, 2, 10, 12, WHITE)
    rect(c, 3, 2, 10, 12, DARK)
    for y in (4, 7, 10):
        rect(c, 5, y, 2, 2, BLUE)
        fill(c, 8, y, 3, 1, DARK)
    line(c, 5, 5, 6, 6, GREEN)
    line(c, 6, 6, 8, 4, GREEN)
    put(c, 11, 11, ORANGE)


def icon_imageview(c: list[list[tuple[int, int, int, int]]]) -> None:
    fill(c, 2, 3, 12, 10, WHITE)
    rect(c, 2, 3, 12, 10, DARK)
    fill(c, 3, 4, 10, 8, rgba(204, 232, 246))
    fill(c, 4, 10, 8, 2, GREEN)
    line(c, 4, 11, 7, 8, GREEN)
    line(c, 7, 8, 10, 11, GREEN)
    fill(c, 10, 5, 2, 2, YELLOW)


def icon_paint(c: list[list[tuple[int, int, int, int]]]) -> None:
    """Paint palette and brush mark for the drawing application."""
    fill(c, 2, 9, 10, 4, WHITE)
    rect(c, 2, 9, 10, 4, DARK)
    for x, swatch in ((4, RED), (6, YELLOW), (8, GREEN), (10, BLUE)):
        put(c, x, 10, swatch)
    line(c, 8, 7, 13, 2, ORANGE)
    line(c, 9, 8, 14, 3, DARK)
    fill(c, 12, 2, 3, 2, ORANGE)
    put(c, 8, 7, BLUE)


def icon_diskmgr(c: list[list[tuple[int, int, int, int]]]) -> None:
    fill(c, 3, 4, 10, 2, LIGHT)
    rect(c, 3, 4, 10, 2, DARK)
    fill(c, 3, 7, 10, 2, rgba(190, 200, 210))
    rect(c, 3, 7, 10, 2, DARK)
    fill(c, 3, 10, 10, 2, MID)
    rect(c, 3, 10, 10, 2, DARK)
    put(c, 11, 4, GREEN)
    put(c, 11, 7, GREEN)
    put(c, 11, 10, GREEN)


def icon_installer(c: list[list[tuple[int, int, int, int]]]) -> None:
    fill(c, 3, 7, 10, 6, ORANGE)
    rect(c, 3, 7, 10, 6, DARK)
    line(c, 8, 2, 8, 8, BLUE)
    line(c, 5, 6, 8, 9, BLUE)
    line(c, 11, 6, 8, 9, BLUE)


def icon_extra(c, name):
    """Additional artwork for ReliefOS-authored X11 applications."""
    if name == "leonmmcoset":
        color = rgba(229,109,158)
        fill(c, 2, 3, 5, 5, color); fill(c, 9, 3, 5, 5, color)
        fill(c, 3, 6, 10, 4, color)
        for y in range(10, 14): fill(c, y-6, y, 28-2*y, 1, color)
    elif name == "xiaobai":
        fill(c, 3, 5, 10, 8, WHITE); rect(c, 3, 5, 10, 8, MID)
        for x in (3, 10): fill(c, x, 2, 3, 4, LIGHT); put(c, x+1, 3, rgba(229,109,158))
        put(c, 5, 8, BLUE); put(c, 10, 8, BLUE); put(c, 7, 11, DARK); put(c, 8, 11, DARK)
    elif name == "reliefppt":
        fill(c, 1, 1, 14, 10, WHITE); rect(c, 1, 1, 14, 10, ORANGE)
        fill(c, 2, 2, 12, 2, ORANGE)
        fill(c, 3, 6, 4, 1, MID); fill(c, 3, 8, 5, 1, MID)
        fill(c, 10, 5, 3, 5, ORANGE); fill(c, 9, 7, 1, 3, ORANGE)
        line(c, 8, 11, 8, 14, DARK); line(c, 5, 15, 8, 12, DARK); line(c, 11, 15, 8, 12, DARK)
    elif name == "relieftodo":
        draw_document(c, GREEN)
        for y in (4, 8, 12):
            rect(c, 4, y, 3, 3, GREEN)
            fill(c, 9, y+1, 3, 1, MID)
        line(c, 4, 5, 5, 6, GREEN); line(c, 5, 6, 7, 3, GREEN)
    elif name == "reliefplayer":
        fill(c, 1, 1, 14, 14, WHITE); rect(c, 1, 1, 14, 14, BLUE)
        for x, height in ((3, 3), (5, 6), (7, 4)):
            fill(c, x, 12-height, 1, height, BLUE)
        for x in range(5):
            fill(c, 9+x, 4+x//2, 1, 7-x, GREEN)
    elif name == "reliefclipboard":
        fill(c, 3, 2, 10, 13, BLUE)
        rect(c, 3, 2, 10, 13, DARK)
        fill(c, 4, 4, 8, 10, WHITE)
        fill(c, 6, 1, 4, 4, MID)
        for y in (7, 10, 12):
            fill(c, 6, y, 5, 1, BLUE)
    elif name == "reliefcapture":
        fill(c, 1, 2, 13, 10, WHITE); rect(c, 1, 2, 13, 10, DARK)
        fill(c, 2, 3, 11, 2, BLUE)
        put(c, 4, 4, WHITE); put(c, 6, 4, WHITE); put(c, 8, 4, WHITE)
        fill(c, 3, 6, 9, 5, rgba(190, 226, 242))
        put(c, 10, 7, YELLOW); put(c, 11, 7, YELLOW)
        line(c, 3, 10, 6, 7, GREEN); line(c, 6, 7, 8, 9, GREEN)
        line(c, 8, 9, 10, 7, GREEN); line(c, 10, 7, 12, 10, GREEN)
        line(c, 3, 11, 12, 11, BLUE)
        line(c, 6, 13, 10, 10, DARK); line(c, 6, 13, 12, 15, DARK)
        fill(c, 10, 8, 3, 3, ORANGE); put(c, 11, 9, WHITE)
        fill(c, 12, 11, 3, 3, ORANGE); put(c, 13, 12, WHITE)
        put(c, 6, 13, ORANGE)
    elif name == "reliefdiagram":
        line(c, 5, 8, 11, 3, BLUE); line(c, 5, 8, 11, 8, BLUE); line(c, 5, 8, 11, 13, BLUE)
        fill(c, 1, 6, 5, 5, BLUE); rect(c, 1, 6, 5, 5, DARK)
        for y, shade in ((1, GREEN), (6, PURPLE), (11, ORANGE)):
            fill(c, 10, y, 5, 4, shade); rect(c, 10, y, 5, 4, DARK)
    elif name == "reliefmathpp":
        fill(c, 1, 1, 14, 14, WHITE); rect(c, 1, 1, 14, 14, BLUE)
        line(c, 3, 12, 13, 12, MID); line(c, 4, 3, 4, 13, MID)
        for x, y, u, v in ((3,10,5,7), (5,7,7,11), (7,11,10,4), (10,4,13,7)):
            line(c, x, y, u, v, PURPLE)
        line(c, 9, 3, 13, 3, GREEN); line(c, 11, 1, 11, 5, GREEN)
    elif name == "reliefmath":
        draw_document(c, PURPLE)
        fill(c, 6, 5, 3, 1, BLUE)
        line(c, 5, 10, 6, 12, PURPLE)
        line(c, 6, 12, 8, 7, PURPLE)
        line(c, 8, 7, 12, 7, PURPLE)
        fill(c, 10, 4, 2, 1, ORANGE)
    elif name == "reliefword":
        draw_document(c, BLUE)
        fill(c, 4, 4, 8, 2, BLUE)
        line(c, 5, 7, 6, 11, BLUE); line(c, 6, 11, 8, 8, BLUE)
        line(c, 8, 8, 10, 11, BLUE); line(c, 10, 11, 11, 7, BLUE)
    elif name == "reliefexcel":
        fill(c, 2, 1, 12, 14, WHITE); rect(c, 2, 1, 12, 14, GREEN)
        fill(c, 3, 2, 10, 3, GREEN)
        for x in (6,10): fill(c, x, 5, 1, 9, MID)
        for y in (8,11): fill(c, 3, y, 10, 1, MID)
        fill(c, 7, 6, 3, 2, rgba(183,224,194))
    elif name == "doomlauncher":
        fill(c, 3, 2, 10, 9, LIGHT); rect(c, 3, 2, 10, 9, DARK)
        fill(c, 2, 4, 12, 5, LIGHT); fill(c, 4, 5, 3, 3, RED); fill(c, 9, 5, 3, 3, RED)
        fill(c, 5, 11, 6, 3, DARK)
        for x in (5,7,9): fill(c, x, 11, 1, 2, WHITE)
        fill(c, 9, 9, 6, 6, ORANGE)
        for y in range(3): fill(c, 11, 10+y, 3-y, 1, WHITE)
    else:
        return False
    return True


MODERN_APPS = ("reliefhello", "fileman", "reliefsettings", "taskmgr", "reliefdriver", "reliefmind")
FILE_ITEMS = ("folder", "document", "image", "media", "archive", "shortcut", "device")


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


def render_modern(name, size):
    if name == "reliefhello":
        return render_brand_logo(size)
    art = VectorIcon(size)
    navy, steel = rgba(20, 48, 79), rgba(50, 96, 147)
    ice, electric, mint = rgba(234, 246, 255), rgba(41, 150, 236), rgba(97, 230, 188)
    path, box = art.path, art.box

    if name in ("fileman", "folder"):
        box(rgba(147, 89, 26), 4, 12, 56, 43, 8)
        box(rgba(231, 159, 49), 5, 9, 25, 20, 6)
        box(rgba(236, 161, 51), 5, 16, 53, 36, 6)
        box(rgba(251, 195, 80), 5, 22, 54, 32, 7)
        box(rgba(255, 220, 134), 9, 24, 46, 5, 2)
    elif name == "reliefsettings":
        box(navy, 5, 5, 54, 54, 13)
        box(steel, 8, 8, 48, 48, 10)
        for y, knob in ((19, 22), (30, 40), (41, 29)):
            box(navy, 15, y, 34, 5, 2)
            box(ice, knob-4, y-2, 9, 9, 4)
    elif name == "taskmgr":
        box(navy, 4, 8, 56, 43, 9)
        box(steel, 8, 12, 48, 34, 6)
        path(mint, [(12,30),(22,30),(27,21),(32,34),(38,23),(42,30),(52,30),
                    (52,33),(41,33),(38,28),(31,41),(27,28),(24,33),(12,33)])
        box(navy, 22, 53, 20, 5, 2)
    elif name == "reliefdriver":
        box(navy, 11, 11, 42, 42, 10)
        box(steel, 16, 16, 32, 32, 7)
        box(ice, 22, 22, 20, 20, 4)
        box(electric, 26, 26, 12, 12, 2)
        for k in (21, 30, 39):
            for side in (5, 52):
                box(steel, k, side, 4, 7, 1)
                box(steel, side, k, 7, 4, 1)
    elif name == "reliefmind":
        lake, pale = rgba(20, 74, 95), rgba(189, 231, 223)
        box(lake, 4, 4, 56, 56, 14)
        path(pale, [(32, 48), (19, 37), (14, 29), (14, 23), (17, 18), (22, 16),
                    (27, 16), (32, 20), (37, 16), (42, 16), (47, 18), (50, 23),
                    (50, 29), (45, 37)])
        path(lake, [(17, 29), (24, 29), (29, 21), (34, 34), (38, 28), (48, 28),
                    (48, 31), (40, 31), (34, 41), (28, 28), (26, 32), (17, 32)])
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


def draw_icon(name: str) -> list[list[tuple[int, int, int, int]]]:
    if name in MODERN_APPS:
        return render_modern(name, SIZE)
    if name not in ICON_APPS:
        raise ValueError(f'No ReliefOS graphical application artwork for {name}')
    c = blank()
    if icon_extra(c, name):
        pass
    elif name == "fileman":
        icon_fileman(c)
    elif name == "reliefsettings":
        icon_settings(c)
    elif name == "calc":
        icon_calc(c)
    elif name == "minesweeper":
        icon_minesweeper(c)
    elif name == "taskmgr":
        icon_taskmgr(c)
    elif name == "osver":
        icon_osver(c)
    elif name == "network-controller":
        icon_network(c)
        fill(c, 9, 8, 6, 6, WHITE)
        rect(c, 9, 8, 6, 6, DARK)
        line(c, 10, 11, 13, 11, GREEN)
        line(c, 11, 10, 13, 12, GREEN)
        line(c, 11, 12, 13, 10, GREEN)
    elif name == "reliefshare":
        fill(c, 2, 1, 7, 14, DARK)
        fill(c, 3, 3, 5, 9, WHITE)
        fill(c, 5, 13, 1, 1, LIGHT)
        line(c, 7, 6, 14, 6, BLUE)
        line(c, 12, 4, 14, 6, BLUE)
        line(c, 12, 8, 14, 6, BLUE)
        line(c, 7, 10, 14, 10, GREEN)
        line(c, 7, 10, 9, 8, GREEN)
        line(c, 7, 10, 9, 12, GREEN)
    elif name == "reliefdriver":
        fill(c, 2, 2, 12, 12, GREEN)
        rect(c, 2, 2, 12, 12, DARK)
        fill(c, 5, 5, 6, 6, DARK)
        fill(c, 6, 6, 4, 4, LIGHT)
        for pin in (4, 7, 10):
            fill(c, pin, 0, 1, 2, MID)
            fill(c, pin, 14, 1, 2, MID)
            fill(c, 0, pin, 2, 1, MID)
            fill(c, 14, pin, 2, 1, MID)
    elif name == "imageview":
        icon_imageview(c)
    elif name == "paint":
        icon_paint(c)
    elif name == "diskmgr":
        icon_diskmgr(c)
    elif name == "service-controller":
        icon_services(c)
    elif name in {"installer", "reliefpackages"}:
        icon_installer(c)
        if name == "reliefpackages":
            fill(c, 3, 7, 10, 6, ORANGE)
            rect(c, 3, 7, 10, 6, DARK)
            fill(c, 7, 8, 2, 4, YELLOW)
    else:
        draw_document(c, PURPLE)
    return c


def write_bmp(path: Path, pixels: list[list[tuple[int, int, int, int]]]) -> None:
    image_size = BMP_SIZE * BMP_SIZE * 4
    pixel_offset = 14 + 40
    file_size = pixel_offset + image_size
    header = struct.pack("<2sIHHI", b"BM", file_size, 0, 0, pixel_offset)
    dib = struct.pack("<IiiHHIIiiII", 40, BMP_SIZE, -BMP_SIZE, 1, 32, 0,
                      image_size, 2835, 2835, 0, 0)
    data = bytearray()
    for y in range(BMP_SIZE):
        src_y = y * len(pixels) // BMP_SIZE
        for x in range(BMP_SIZE):
            src_x = x * len(pixels) // BMP_SIZE
            r, g, b, a = pixels[src_y][src_x]
            data.extend((b, g, r, a))
    path.write_bytes(header + dib + data)


def write_png(path: Path, pixels: list[list[tuple[int, int, int, int]]], size: int) -> None:
    """RGBA PNG with no external build libraries."""
    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))
    raw = bytearray()
    for y in range(size):
        raw.append(0)
        for x in range(size): raw.extend(pixels[y * len(pixels) // size][x * len(pixels) // size])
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
    for name in apps:
        pixels = draw_icon(name)
        modern = name in MODERN_APPS
        write_bmp(out_dir / f"{name}.bmp", render_modern(name, BMP_SIZE) if modern else pixels)
        if args.theme_dir:
            for size in (16,32,48,64,128,256):
                directory = Path(args.theme_dir) / f'{size}x{size}' / 'apps'
                directory.mkdir(parents=True, exist_ok=True)
                write_png(directory / f'reliefos-{name}.png',
                          render_modern(name, size) if modern else pixels, size)
    if args.file_items:
        directory = Path(args.file_items)
        directory.mkdir(parents=True, exist_ok=True)
        for name in FILE_ITEMS:
            write_png(directory / f'{name}.png', render_modern(name, 18), 18)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
