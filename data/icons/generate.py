#!/usr/bin/python3
# Writes Porthole's app icon at each size the elementary HIG asks for, and its symbolic form. Each size has its own
# geometry, so none is a scaled copy of another. Colours are from the elementary brand palette.
#
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Orbylis Desktop
import math
import os

BANANA = ("#fff394", "#ffe16b", "#f9c440", "#d48e15", "#ad5f00")
BRASS_EDGE = "#804b00"
BLUE100, BLUE500, BLUE700, BLUE900 = "#8cd5ff", "#3689e6", "#0d52bf", "#002e99"
MINT300, MINT700 = "#43d6b5", "#0e9a83"
SILVER100, SILVER300, SILVER900, SLATE300, SLATE700 = "#fafafa", "#d4d4d4", "#555761", "#95a3ab", "#273445"

# canvas: centre, outer and glass radius, rivets (count, orbit, radius), window (x, y, width, height, titlebar, corner)
# and the cursor's path, each drawn for that size
SIZES = {
    16: dict(c=(8, 8), outer=6.5, glass=4, rivets=None, window=(6, 6, 5, 4, 1, 0.5), cursor=None),
    24: dict(c=(12, 12), outer=9.5, glass=6.5, rivets=None, window=None,
             cursor="M10.5 8.5V16.5L12.5 14.6L13.8 17.3L15.6 16.4L14.3 13.8H17Z"),
    32: dict(c=(16, 16), outer=13.5, glass=9, rivets=(4, 11.3, 1), window=(11, 11, 9, 7, 2, 1),
             cursor="M17.5 15.5V23L19.4 21.2L20.6 23.8L22.5 22.9L21.3 20.5H23.8Z"),
    48: dict(c=(24, 24), outer=19.5, glass=13, rivets=(4, 16.3, 1.3), window=(15, 17, 15, 11, 3, 1.5),
             cursor="M26.5 23.5V32.5L28.8 30.3L30.3 33.7L32.6 32.6L31 29.5H34Z"),
    64: dict(c=(32, 32), outer=25.5, glass=17.5, rivets=(8, 21.5, 1.4), window=(20, 23, 20, 14, 4, 2),
             cursor="M35.5 31.5V43.5L38.5 40.5L40.5 45L43.5 43.5L41.5 39.5H45.5Z"),
    128: dict(c=(64, 65), outer=52, glass=36, rivets=(8, 44, 3), window=(40, 47, 40, 28, 8, 3),
              cursor="M70 64V88L76 82L80 91L86 88.5L82 80H90Z"),
}


def gradient(name, stops, extra='x1="0" y1="0" x2="0" y2="1"'):
    inner = "".join(f'<stop offset="{o}" stop-color="{c}" stop-opacity="{a}"/>' for o, c, a in stops)
    return f'<linearGradient id="{name}" {extra}>{inner}</linearGradient>'


def number(value):
    return f"{value:.2f}".rstrip("0").rstrip(".")


def icon(size, c, outer, glass, rivets, window, cursor):
    cx, cy = c
    height = max(2, round(size * 0.078))
    top = cy + outer - height * 0.4
    width = outer * 1.3
    left = cx - width / 2
    end = max(1, outer * 0.1)

    def at(a, b):
        return f"{number(cx + a * glass)} {number(cy + b * glass)}"

    out = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        "<!-- SPDX-License-Identifier: GPL-3.0-or-later; SPDX-FileCopyrightText: 2026 Orbylis Desktop. "
        "From generate.py -->",
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{size}" height="{size}" viewBox="0 0 {size} {size}">',
        "<defs>",
        gradient("brass", [(0, BANANA[0], 1), (0.25, BANANA[1], 1), (0.65, BANANA[2], 1), (1, BANANA[3], 1)]),
        gradient("bevel", [(0, BANANA[4], 1), (1, BANANA[1], 1)]),
        gradient("sky", [(0, BLUE700, 1), (0.55, BLUE500, 1), (1, BLUE100, 1)]),
        gradient("edge", [(0, "#fff", 1), (0.12, "#fff", 0.24), (0.9, "#fff", 0.16), (1, "#fff", 0.45)]),
        gradient("floor", [(0, "#000", 0), (0.5, "#000", 0.6), (1, "#000", 0)]),
        '<radialGradient id="left" cx="1" cy="0.5" r="1"><stop offset="0" stop-opacity="0.6"/>'
        '<stop offset="0.5" stop-opacity="0"/></radialGradient>',
        '<radialGradient id="right" cx="0" cy="0.5" r="1"><stop offset="0" stop-opacity="0.6"/>'
        '<stop offset="0.5" stop-opacity="0"/></radialGradient>',
        f'<clipPath id="glass"><circle cx="{cx}" cy="{cy}" r="{glass}"/></clipPath>',
        "</defs>",
        '<g opacity="0.6">'
        f'<rect x="{number(left)}" y="{number(top)}" width="{number(width)}" height="{height}" fill="url(#floor)"/>'
        f'<rect x="{number(left - end)}" y="{number(top)}" width="{number(end)}" height="{height}" fill="url(#left)"/>'
        f'<rect x="{number(left + width)}" y="{number(top)}" width="{number(end)}" height="{height}" '
        'fill="url(#right)"/></g>',
        f'<circle cx="{cx}" cy="{cy}" r="{outer}" fill="url(#brass)"/>',
        f'<circle cx="{cx}" cy="{cy}" r="{outer}" fill="none" stroke="{BRASS_EDGE}" stroke-opacity="0.8"/>',
        f'<circle cx="{cx}" cy="{cy}" r="{number(outer - 1)}" fill="none" stroke="url(#edge)"/>',
        f'<circle cx="{cx}" cy="{cy}" r="{number(glass + max(1, size * 0.028))}" fill="url(#bevel)"/>',
        '<g clip-path="url(#glass)">',
        f'<rect x="{cx - glass}" y="{cy - glass}" width="{2 * glass}" height="{2 * glass}" fill="url(#sky)"/>',
        f'<path d="M{at(-1, .45)}C{at(-.6, .05)} {at(-.25, .1)} {at(.1, .4)}S{at(.7, .2)} {at(1, .25)}'
        f'V{number(cy + glass)}H{number(cx - glass)}Z" fill="{MINT300}"/>',
        f'<path d="M{at(-1, .75)}C{at(-.55, .45)} {at(-.1, .5)} {at(.3, .72)}S{at(.8, .62)} {at(1, .55)}'
        f'V{number(cy + glass)}H{number(cx - glass)}Z" fill="{MINT700}"/>',
    ]
    if window:
        x, y, w, h, bar, r = window
        out += [
            f'<rect x="{x}" y="{y + 1}" width="{w}" height="{h}" rx="{r}" fill="#000" opacity="0.15"/>',
            f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" fill="{SILVER100}"/>',
            f'<path d="M{x} {y + bar}V{number(y + r)}q0 {-r} {r} {-r}h{number(w - 2 * r)}q{r} 0 {r} {r}'
            f'V{y + bar}Z" fill="{SILVER300}"/>',
        ]
        if size == 128:
            out += [
                f'<circle cx="45" cy="51" r="1.5" fill="{SILVER900}"/>',
                f'<rect x="45" y="60" width="23" height="3" rx="1.5" fill="{SLATE300}"/>',
                f'<rect x="45" y="67" width="16" height="3" rx="1.5" fill="{SLATE300}"/>',
            ]
        if size == 64:
            out.append(f'<rect x="23" y="30" width="11" height="2" fill="{SLATE300}"/>')
    if cursor:
        stroke = 1.5 if size >= 64 else 1
        out += [
            f'<path d="{cursor}" transform="translate(0 1)" fill="#000" opacity="0.15"/>',
            f'<path d="{cursor}" fill="#fff" stroke="{SLATE700}" stroke-width="{stroke}" stroke-linejoin="round"/>',
        ]
    if size >= 32:
        out.append(f'<path d="M{at(-.93, -.12)}C{at(-.8, -.62)} {at(-.45, -.9)} {at(.1, -.95)}'
                   f'C{at(-.35, -.7)} {at(-.68, -.45)} {at(-.93, -.12)}Z" fill="#fff" opacity="0.3"/>')
    out += [
        "</g>",
        f'<circle cx="{cx}" cy="{cy}" r="{glass}" fill="none" stroke="{BLUE900}" stroke-opacity="0.6"/>',
    ]
    if rivets:
        count, orbit, radius = rivets
        for i in range(count):
            angle = (i + 0.5) * 2 * math.pi / count
            x, y = number(cx + orbit * math.cos(angle)), cy + orbit * math.sin(angle)
            out.append(f'<circle cx="{x}" cy="{number(y + 0.8)}" r="{radius}" fill="#000" opacity="0.15"/>')
            out.append(f'<circle cx="{x}" cy="{number(y)}" r="{radius}" fill="url(#brass)" stroke="{BANANA[4]}" '
                       f'stroke-width="{1 if size >= 64 else 0.6}"/>')
    out.append("</svg>")
    return "\n".join(out) + "\n"


SYMBOLIC = """<?xml version="1.0" encoding="UTF-8"?>
<!-- SPDX-License-Identifier: GPL-3.0-or-later; SPDX-FileCopyrightText: 2026 Orbylis Desktop. From generate.py -->
<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16">
<path fill="#555761" d="M8 1a7 7 0 1 0 0 14A7 7 0 0 0 8 1zm0 2a5 5 0 1 1 0 10A5 5 0 0 1 8 3zM6.5 5.5v5.7l1.4-1.3.8 1.8 1.3-.6-.9-1.7h1.9z"/>
</svg>
"""

if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    for size, parts in SIZES.items():
        with open(os.path.join(here, f"{size}.svg"), "w") as file:
            file.write(icon(size, **parts))
    os.makedirs(os.path.join(here, "symbolic"), exist_ok=True)
    with open(os.path.join(here, "symbolic", "symbolic.svg"), "w") as file:
        file.write(SYMBOLIC)
