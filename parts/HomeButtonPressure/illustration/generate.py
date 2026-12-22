#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: 2026 The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
"""Draws res/raw/lottie_home_button.json, the animation on top of the settings page.

It shows the front of a Galaxy S9+ (all sizes below are in millimetres, measured
from the middle of the phone), moves in on the Home button, presses it and
releases it. Outlines spread from the phone with the click of each.

Colors named after a Material role (".primary") follow the theme of the device,
see LottieColorUtils in SettingsLib. The values here are only the fallback.
"""

import json
import re
import sys

W, H, FPS, END = 412, 300, 60, 330

COLORS = {
    ".surfaceContainer": "1e1f25",
    ".surfaceContainerHighest": "33343a",
    ".surface": "121318",
    ".onSurface": "e3e2e9",
    ".outline": "8f9099",
    ".primary": "b4c5ff",
    ".primaryContainer": "31447a",
    ".secondary": "c1c5dd",
    ".tertiary": "e2bbdb",
    # The front glass is black on every S9+
    "glass": "08080a",
    "lens": "1d2030",
}

BODY_W, BODY_H, BODY_R = 73.8, 158.1, 11.0
BEZEL_TOP, BEZEL_BOTTOM = 8.21, 6.99
SCREEN_W, SCREEN_H, SCREEN_R = 69.0, BODY_H - BEZEL_TOP - BEZEL_BOTTOM, 7.6
SCREEN_Y = (BEZEL_TOP - BEZEL_BOTTOM) / 2
SCREEN_TOP, SCREEN_BOTTOM = SCREEN_Y - SCREEN_H / 2, SCREEN_Y + SCREEN_H / 2

# The navigation bar of Android: 48 dp high, with a button at each quarter of the width
DP = SCREEN_W / 411
NAV_Y = SCREEN_BOTTOM - 24 * DP
NAV_DX = SCREEN_W / 4
NAV_ICON = 1.2 * DP  # a little larger than on the phone, to read well in a small picture

# SystemUI's ic_sysbar_back, ic_sysbar_home and ic_sysbar_recent, on a 20 dp square
ICON_BACK = ("M15.5417 1.66669C15.1833 1.66669 14.8417 1.76669 14.5333 1.94169L3.21667 8.74169"
             "C2.775 9.00002 2.5 9.48335 2.5 10C2.5 10.5167 2.775 11 3.21667 11.2584L14.5333 18.05"
             "C14.8417 18.2334 15.1833 18.325 15.5417 18.325C16.625 18.325 17.5 17.45 17.5 16.3667"
             "V3.62502C17.5 2.54169 16.625 1.66669 15.5417 1.66669Z")
ICON_HOME = ("M10.0001 18.3334C5.40008 18.3334 1.66675 14.6 1.66675 10C1.66675 5.40002 5.40008"
             " 1.66669 10.0001 1.66669C14.6001 1.66669 18.3334 5.40002 18.3334 10C18.3334 14.6"
             " 14.6001 18.3334 10.0001 18.3334Z")
ICON_RECENTS = ("M4.47634 2.5H15.5241C16.6164 2.5 17.5002 3.38382 17.5002 4.4761V15.5239C17.5002"
                " 16.6162 16.6164 17.5 15.5241 17.5H4.47634C3.38407 17.5 2.50024 16.6162 2.50024"
                " 15.5239V4.4761C2.50024 3.38382 3.38407 2.5 4.47634 2.5Z")

# Timeline, in frames
ZOOM_IN = (36, 84)
TOUCH = 92
PRESS = 116
RELEASE = 172
ZOOM_OUT = (206, 254)
BACK_TO_APP = (302, 324)

FAR, NEAR = 1.68, 4.75  # pixels per millimetre


# --- properties ---------------------------------------------------------------

def value(v):
    return {"a": 0, "k": v}


def keys(*frames, ease=(0.3, 0.0, 0.2, 1.0)):
    """Animate through (frame, value) pairs."""
    out = []
    for i, (t, v) in enumerate(frames):
        v = list(v) if isinstance(v, (list, tuple)) else [v]
        k = {"t": t, "s": v}
        if i + 1 < len(frames):
            n = len(v)
            k["o"] = {"x": [ease[0]] * n, "y": [ease[1]] * n}
            k["i"] = {"x": [ease[2]] * n, "y": [ease[3]] * n}
        out.append(k)
    return {"a": 1, "k": out}


def prop(v):
    return v if isinstance(v, dict) else value(list(v) if isinstance(v, tuple) else v)


# --- shapes -------------------------------------------------------------------

def paint(kind, color, opacity=100, width=None):
    c = COLORS[color]
    rgba = [round(int(c[i:i + 2], 16) / 255, 4) for i in (0, 2, 4)] + [1]
    p = {"ty": kind, "nm": color, "c": value(rgba), "o": prop(opacity)}
    if kind == "fl":
        p["r"] = 1
    else:
        p.update(w=prop(width), lc=2, lj=2)
    return p


def group(shapes, *paints, at=(0, 0), scale=100, opacity=100):
    s = scale if isinstance(scale, dict) else (scale, scale)
    return {"ty": "gr", "it": [*shapes, *paints, {
        "ty": "tr", "p": prop(at), "a": value([0, 0]), "s": prop(s),
        "r": value(0), "o": prop(opacity), "sk": value(0), "sa": value(0)}]}


def rect(x, y, w, h, r):
    return {"ty": "rc", "p": value([x, y]), "s": value([w, h]), "r": value(r)}


def dot(x, y, d):
    return {"ty": "el", "p": value([x, y]), "s": prop(d if isinstance(d, dict) else (d, d))}


def line(points, closed=False):
    zero = [[0, 0] for _ in points]
    return {"ty": "sh", "ks": value({"i": zero, "o": zero, "v": [list(p) for p in points],
                                     "c": closed})}


def icon(path):
    """A closed vector drawable path (absolute M, L, H, V, C), centered and in millimetres."""
    points, before, after = [], [], []

    def scaled(x, y):
        return [round((x - 10) * NAV_ICON, 3), round((y - 10) * NAV_ICON, 3)]

    def add(p, control=None):
        points.append(p)
        before.append(control or p)
        after.append(p)

    x = y = 0
    for command, numbers in re.findall(r"([MLHVCZ])([^MLHVCZ]*)", path):
        n = [float(v) for v in numbers.split()]
        if command in "ML":
            x, y = n
        elif command == "H":
            x = n[0]
        elif command == "V":
            y = n[0]
        elif command == "C":
            for i in range(0, len(n), 6):
                after[-1] = scaled(*n[i:i + 2])
                x, y = n[i + 4:i + 6]
                add(scaled(x, y), scaled(*n[i + 2:i + 4]))
            continue
        else:
            break
        add(scaled(x, y))
    # The last point is the first one again
    before[0] = before.pop()
    points.pop()
    after.pop()

    def relative(controls):
        return [[round(c[0] - p[0], 3), round(c[1] - p[1], 3)]
                for c, p in zip(controls, points)]

    return {"ty": "sh", "ks": value({"v": points, "i": relative(before), "o": relative(after),
                                     "c": True})}


# --- layers -------------------------------------------------------------------

def layer(index, name, shapes, parent=None, at=(0, 0), anchor=(0, 0), scale=(100, 100),
          opacity=100):
    def vec(v):
        if isinstance(v, dict):
            for k in v["k"]:
                k["s"] = k["s"] + ([100] if v is scale else [0]) * (3 - len(k["s"]))
            return v
        return value(list(v) + ([100] if v is scale else [0]))

    ks = {"p": vec(at), "a": vec(anchor), "s": vec(scale), "r": value(0), "o": prop(opacity)}
    out = {"ddd": 0, "ind": index, "ty": 4, "nm": name, "sr": 1, "ks": ks, "ao": 0,
           "shapes": shapes, "ip": 0, "op": END, "st": 0, "bm": 0}
    if parent:
        out["parent"] = parent
    return out


def screen(color):
    return group([rect(0, SCREEN_Y, SCREEN_W, SCREEN_H, SCREEN_R)], paint("fl", color))


def camera():
    """The whole phone is drawn in millimetres on this layer and moved by it."""
    far, near = (206, 150), (206, 204 - NAV_Y * NEAR)
    move = keys((0, far), (ZOOM_IN[0], far), (ZOOM_IN[1], near), (ZOOM_OUT[0], near),
                (ZOOM_OUT[1], far))
    f, n = (FAR * 100,) * 2, (NEAR * 100,) * 2
    size = keys((0, f), (ZOOM_IN[0], f), (ZOOM_IN[1], n), (ZOOM_OUT[0], n), (ZOOM_OUT[1], f))
    return move, size


def clicks():
    """Outlines that spread from the phone: two for the press, a lighter one for the release."""
    out = []
    ease = (0.2, 0.3, 0.6, 1.0)
    for start, strength in ((PRESS, 100), (PRESS + 11, 100), (RELEASE, 60)):
        end = start + 30
        out.append(group(
            [{"ty": "rc", "p": value([0, 0]),
              "s": keys((start, (BODY_W + 0.6, BODY_H + 0.6)), (end, (BODY_W + 11, BODY_H + 11)),
                        ease=ease),
              "r": keys((start, BODY_R), (end, BODY_R + 5), ease=ease)}],
            paint("st", ".primary", width=keys((start, 1.7), (end, 0.4)),
                  opacity=keys((start - 1, 0), (start, strength), (end, 0),
                               ease=(0.4, 0.0, 0.8, 0.6)))))
    return out


def finger():
    d = keys((TOUCH, (15, 15)), (TOUCH + 12, (11.5, 11.5)), (PRESS - 8, (11.5, 11.5)),
             (PRESS, (9.4, 9.4)), (RELEASE - 4, (9.4, 9.4)), (RELEASE + 6, (12, 12)),
             (RELEASE + 20, (15, 15)))
    o = keys((TOUCH, 0), (TOUCH + 12, 40), (PRESS - 8, 40), (PRESS, 75), (RELEASE - 4, 75),
             (RELEASE + 6, 40), (RELEASE + 20, 0))
    return [group([dot(0, NAV_Y, d)], paint("fl", ".primary", opacity=o))]


def navigation():
    press = keys((PRESS - 6, (100, 100)), (PRESS, (74, 74)), (RELEASE - 3, (74, 74)),
                 (RELEASE + 5, (108, 108)), (RELEASE + 14, (100, 100)))
    ink = paint("fl", ".onSurface")
    return [
        group([icon(ICON_HOME)], ink, at=(0, NAV_Y), scale=press),
        group([icon(ICON_BACK)], ink, at=(-NAV_DX, NAV_Y)),
        group([icon(ICON_RECENTS)], ink, at=(NAV_DX, NAV_Y)),
    ]


def app():
    y = SCREEN_TOP
    out = [
        group([rect(-14, y + 15.5, 30, 4.4, 2.2)], paint("fl", ".onSurface")),
        group([dot(26, y + 15.5, 6.4)], paint("fl", ".primary")),
        group([rect(0, y + 38, 59, 28, 5)], paint("fl", ".primaryContainer")),
        group([line([(-23, y + 46), (-10, y + 35), (-3, y + 41), (9, y + 30), (23, y + 43)])],
              paint("st", ".surface", width=1.8)),
    ]
    for i, w in enumerate((30, 24, 33, 21)):
        top = y + 63 + i * 16.2
        out += [
            group([dot(-24.5, top, 9)], paint("fl", ".secondary" if i % 2 else ".tertiary")),
            group([rect(-15 + w / 2, top - 1.9, w, 2.4, 1.2)], paint("fl", ".onSurface")),
            group([rect(-15 + w * 0.35, top + 2.3, w * 0.7, 1.8, 0.9)],
                  paint("fl", ".outline")),
        ]
    out.append(screen(".surfaceContainerHighest"))
    return out


def launcher():
    y = SCREEN_TOP
    ink = ".onSurface"
    out = [
        group([rect(-13, y + 21, 26, 7.5, 3.75)], paint("fl", ink)),
        group([rect(-17, y + 29.5, 18, 2.4, 1.2)], paint("fl", ink, opacity=60)),
    ]
    tones = (".primary", ".tertiary", ".secondary", ".primary",
             ".secondary", ".primary", ".tertiary", ".secondary")
    for i, tone in enumerate(tones):
        x = -24 + (i % 4) * 16
        out.append(group([rect(x, y + 77 + (i // 4) * 17, 9.6, 9.6, 3.6)], paint("fl", tone)))
    for i, tone in enumerate((".tertiary", ".primary", ".secondary", ".primary")):
        out.append(group([rect(-24 + i * 16, y + 118, 9.6, 9.6, 3.6)], paint("fl", tone)))
    out.append(screen(".surface"))
    return out


def phone():
    top = -BODY_H / 2
    y = top + 3.9
    left, right = -BODY_W / 2, BODY_W / 2
    return [
        group([rect(0, y, 11.5, 1.2, 0.6)], paint("fl", ".outline", opacity=70)),
        # notification LED, infrared LED, proximity sensor | camera, iris camera
        group([dot(-26.5, y, 1.0), dot(-20.5, y, 2.4), dot(-12.5, y, 1.7), dot(14.5, y, 3.5),
               dot(24, y, 2.8)], paint("fl", "lens")),
        group([dot(14.5, y, 1.3)], paint("fl", ".outline", opacity=50)),
        group([rect(0, 0, BODY_W, BODY_H, BODY_R)], paint("st", ".outline", width=0.9),
              paint("fl", "glass")),
        # volume, Bixby and power keys
        group([rect(left - 0.5, -36, 1.4, 22, 0.7), rect(left - 0.5, -14.5, 1.4, 10.5, 0.7),
               rect(right + 0.5, -23, 1.4, 11.5, 0.7)], paint("fl", ".outline")),
    ]


def build():
    move, size = camera()
    # The app shrinks away on the first click, and is back before the loop restarts
    middle = (0, SCREEN_Y + 18)
    leave = PRESS + 2
    app_size = keys((leave, (100, 100)), (leave + 30, (42, 42)), (BACK_TO_APP[0] - 1, (42, 42)),
                    (BACK_TO_APP[0], (92, 92)), (BACK_TO_APP[1], (100, 100)))
    app_alpha = keys((leave + 6, 100), (leave + 26, 0), (BACK_TO_APP[0], 0),
                     (BACK_TO_APP[1], 100))

    layers = [
        layer(1, "camera", [], at=move, scale=size),
        layer(2, "clicks", clicks(), parent=1),
        layer(3, "navigation", navigation(), parent=1),
        layer(4, "finger", finger(), parent=1),
        layer(5, "app", app(), parent=1, at=middle, anchor=middle, scale=app_size,
              opacity=app_alpha),
        layer(6, "launcher", launcher(), parent=1),
        layer(7, "phone", phone(), parent=1),
        layer(8, "background", [group([rect(W / 2, H / 2, W, H, 28)],
                                      paint("fl", ".surfaceContainer"))]),
    ]
    return {"v": "5.9.0", "fr": FPS, "ip": 0, "op": END, "w": W, "h": H, "nm": "Home button",
            "ddd": 0, "assets": [], "layers": layers, "markers": []}


if __name__ == "__main__":
    with open(sys.argv[1], "w", encoding="utf-8") as f:
        json.dump(build(), f, separators=(",", ":"))
        f.write("\n")
