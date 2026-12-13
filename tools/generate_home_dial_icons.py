#!/usr/bin/env python3
"""Generate crisp 2px bold-outline 1-bit icons (32x32 and 24x24) for the home dial.

Outputs:
  - components/apps/pages/home_dial_icons.h
  - artifacts/home-dial-icons-preview.png (visual inspection sheet)
"""
from pathlib import Path
import math
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
OUT_HEADER = ROOT / "components/apps/pages/home_dial_icons.h"
OUT_SHEET = ROOT / "artifacts/home-dial-icons-preview.png"


def make_canvas(n):
    return Image.new("1", (n, n), 0)


def px(im, x, y, val=1):
    n = im.size[0]
    ix, iy = int(round(x)), int(round(y))
    if 0 <= ix < n and 0 <= iy < n:
        im.putpixel((ix, iy), val)


def thick_line(im, x0, y0, x1, y1, w=2, val=1):
    """Crisp pixel-aligned line with controlled thickness (no AA blur)."""
    dx = x1 - x0
    dy = y1 - y0
    steps = max(int(math.ceil(max(abs(dx), abs(dy)) * 2)), 1)
    r = (w - 1) / 2.0
    for i in range(steps + 1):
        t = i / steps
        cx = x0 + dx * t
        cy = y0 + dy * t
        x_lo = int(math.floor(cx - r))
        x_hi = int(math.ceil(cx + r))
        y_lo = int(math.floor(cy - r))
        y_hi = int(math.ceil(cy + r))
        for yy in range(y_lo, y_hi + 1):
            for xx in range(x_lo, x_hi + 1):
                if (xx - cx) ** 2 + (yy - cy) ** 2 <= (r + 0.35) ** 2:
                    px(im, xx, yy, val)


def rect_outline(im, x0, y0, x1, y1, w=2, r=0, val=1):
    d = ImageDraw.Draw(im)
    if r > 0:
        d.rounded_rectangle([x0, y0, x1, y1], radius=r, outline=val, width=w)
    else:
        d.rectangle([x0, y0, x1, y1], outline=val, width=w)


def rect_fill(im, x0, y0, x1, y1, r=0, val=1):
    d = ImageDraw.Draw(im)
    if r > 0:
        d.rounded_rectangle([x0, y0, x1, y1], radius=r, fill=val)
    else:
        d.rectangle([x0, y0, x1, y1], fill=val)


def circle_outline(im, cx, cy, rad, w=2, val=1):
    n = im.size[0]
    r_out = rad + 0.35
    r_in = max(0.0, rad - w + 0.35)
    for y in range(n):
        for x in range(n):
            dist = math.hypot(x - cx, y - cy)
            if r_in <= dist <= r_out:
                im.putpixel((x, y), val)


def circle_fill(im, cx, cy, rad, val=1):
    n = im.size[0]
    for y in range(n):
        for x in range(n):
            if math.hypot(x - cx, y - cy) <= rad + 0.25:
                im.putpixel((x, y), val)


def arc_outline(im, cx, cy, rad, a0_deg, a1_deg, w=2, val=1):
    """Draw circular arc (0 deg = +X, 90 deg = +Y, angles in degrees)."""
    n = im.size[0]
    r_out = rad + 0.35
    r_in = max(0.0, rad - w + 0.35)
    for y in range(n):
        for x in range(n):
            dx, dy = x - cx, y - cy
            dist = math.hypot(dx, dy)
            if r_in <= dist <= r_out:
                ang = math.degrees(math.atan2(dy, dx))
                # Normalize ang into [a0_deg, a0_deg + 360)
                while ang < a0_deg:
                    ang += 360.0
                while ang >= a0_deg + 360.0:
                    ang -= 360.0
                if ang <= a1_deg:
                    im.putpixel((x, y), val)


# ---------------- 16 Hand-crafted 2px bold outline icons ----------------

def draw_radio(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    # Body
    x0, y0, x1, y1 = int(round(3*s)), int(round(11*s)), int(round(28*s)), int(round(27*s))
    rect_outline(im, x0, y0, x1, y1, w=w, r=int(round(3*s)))
    # Antenna
    thick_line(im, int(round(8*s)), y0, int(round(22*s)), int(round(4*s)), w=w)
    # Signal arc at antenna tip
    arc_outline(im, int(round(23*s)), int(round(6*s)), 4*s, -60, 25, w=w)
    # Speaker circle on left
    scx, scy = int(round(10.5*s)), int(round(19*s))
    circle_outline(im, scx, scy, 4.3*s, w=w)
    circle_fill(im, scx, scy, 1.0*s)
    # Tuning lines + knob on right
    rx0, rx1 = int(round(18*s)), int(round(25*s))
    rect_fill(im, rx0, int(round(15*s)), rx1, int(round(15*s)) + 1)
    rect_fill(im, rx0, int(round(19*s)), rx1, int(round(19*s)) + 1)
    rect_fill(im, rx0, int(round(23*s)), int(round(22*s)), int(round(23*s)) + 1)
    return im


def draw_weather_clock(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    # Sun behind cloud (top-left)
    scx, scy = 11.5 * s, 11.5 * s
    circle_outline(im, scx, scy, 4.5 * s, w=w)
    for deg in (-135, -90, -45, 180):
        rad = math.radians(deg)
        thick_line(im, scx + 6.8*s*math.cos(rad), scy + 6.8*s*math.sin(rad),
                   scx + 8.8*s*math.cos(rad), scy + 8.8*s*math.sin(rad), w=w)
    # Cloud silhouette (filled mask then carved inner for crisp 2px outline)
    mask = make_canvas(n)
    c1 = (12.5*s, 21.0*s, 5.5*s)
    c2 = (18.5*s, 17.5*s, 6.2*s)
    c3 = (23.5*s, 21.0*s, 5.0*s)
    for cx, cy, r in (c1, c2, c3):
        circle_fill(mask, cx, cy, r)
    rect_fill(mask, int(round(12*s)), int(round(20*s)), int(round(24*s)), int(round(26.5*s)))
    # Clear sun behind cloud
    for y in range(n):
        for x in range(n):
            if mask.getpixel((x, y)):
                im.putpixel((x, y), 0)
    # Draw 2px cloud outline by eroding mask by 2px
    for y in range(n):
        for x in range(n):
            if not mask.getpixel((x, y)):
                continue
            inner = True
            for dy in (-2, -1, 0, 1, 2):
                for dx in (-2, -1, 0, 1, 2):
                    if dx*dx + dy*dy > 4:
                        continue
                    nx, ny = x + dx, y + dy
                    if not (0 <= nx < n and 0 <= ny < n and mask.getpixel((nx, ny))):
                        inner = False
                        break
                if not inner:
                    break
            if not inner:
                im.putpixel((x, y), 1)
    return im


def draw_book(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    mid = n // 2
    # Left & right pages
    rect_outline(im, int(round(3*s)), int(round(6*s)), mid, int(round(25*s)), w=w, r=int(round(2*s)))
    rect_outline(im, mid - 1, int(round(6*s)), int(round(28*s)), int(round(25*s)), w=w, r=int(round(2*s)))
    # Crisp text lines on both pages
    for ly in (11, 16, 20):
        y = int(round(ly * s))
        rect_fill(im, int(round(6.5*s)), y, mid - int(round(3.5*s)), y + 1)
        rect_fill(im, mid + int(round(2.5*s)), y, int(round(24.5*s)), y + 1)
    return im


def draw_mp3(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    # Two stems + thick angled top beam
    x1, x2 = int(round(12*s)), int(round(25*s))
    y_top1, y_top2 = int(round(7*s)), int(round(5*s))
    y_bot1, y_bot2 = int(round(23*s)), int(round(20*s))
    thick_line(im, x1, y_top1, x1, y_bot1, w=w)
    thick_line(im, x2, y_top2, x2, y_bot2, w=w)
    thick_line(im, x1, y_top1, x2, y_top2, w=max(2, int(round(3*s))))
    thick_line(im, x1, y_top1 + int(round(4*s)), x2, y_top2 + int(round(4*s)), w=w)
    # Noteheads (bold circles)
    circle_fill(im, x1 - 3*s, y_bot1, 3.6*s)
    circle_fill(im, x2 - 3*s, y_bot2, 3.6*s)
    # Inner cutout for 2px outline look at 32px
    if n >= 32:
        circle_fill(im, x1 - 3*s, y_bot1, 1.3*s, val=0)
        circle_fill(im, x2 - 3*s, y_bot2, 1.3*s, val=0)
    return im


def draw_gamepad(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    # Rounded controller body
    rect_outline(im, int(round(2*s)), int(round(8*s)), int(round(29*s)), int(round(24*s)), w=w, r=int(round(6*s)))
    # D-pad on left
    dx, dy = int(round(9.5*s)), int(round(16*s))
    arm = int(round(3.2*s))
    rect_fill(im, dx - arm, dy - 1, dx + arm, dy)
    rect_fill(im, dx - 1, dy - arm, dx, dy + arm)
    # Two action buttons on right
    circle_fill(im, 20.5*s, 17.5*s, 1.7*s)
    circle_fill(im, 24.5*s, 14.5*s, 1.7*s)
    return im


def draw_games(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    mid = (n - 1) / 2.0
    # Arcade base
    rect_outline(im, int(round(4*s)), int(round(20*s)), int(round(27*s)), int(round(27*s)), w=w, r=int(round(2*s)))
    # Stick
    thick_line(im, mid, int(round(20*s)), mid, int(round(11*s)), w=w)
    # Knob
    circle_outline(im, mid, 8.5*s, 4.5*s, w=w)
    # Small button on base right
    rect_fill(im, int(round(21*s)), int(round(18*s)), int(round(24*s)), int(round(20*s)))
    return im


def draw_settings(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    cx = cy = (n - 1) / 2.0
    # 8 gear teeth
    for i in range(8):
        ang = math.radians(i * 45)
        thick_line(im, cx + 8.5*s*math.cos(ang), cy + 8.5*s*math.sin(ang),
                   cx + 12.2*s*math.cos(ang), cy + 12.2*s*math.sin(ang), w=max(2, int(round(3*s))))
    # Clear inside of gear ring then draw clean outer & inner rings
    circle_fill(im, cx, cy, 8.5*s, val=0)
    circle_outline(im, cx, cy, 9.2*s, w=w)
    circle_outline(im, cx, cy, 4.2*s, w=w)
    return im


def draw_alarm(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    cx, cy = (n - 1) / 2.0, 17.0 * s
    # Clock body
    circle_outline(im, cx, cy, 9.5*s, w=w)
    # Twin bells (top-left & top-right arcs)
    arc_outline(im, cx - 7.5*s, 7.5*s, 3.8*s, 150, 320, w=w)
    arc_outline(im, cx + 7.5*s, 7.5*s, 3.8*s, 220, 390, w=w)
    # Two feet
    thick_line(im, cx - 6*s, 25*s, cx - 8.5*s, 28*s, w=w)
    thick_line(im, cx + 6*s, 25*s, cx + 8.5*s, 28*s, w=w)
    # Hands
    thick_line(im, cx, cy, cx, cy - 5.2*s, w=w)
    thick_line(im, cx, cy, cx + 4.2*s, cy + 2.2*s, w=w)
    return im


def draw_memo(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    # Page outline
    rect_outline(im, int(round(5*s)), int(round(4*s)), int(round(26*s)), int(round(28*s)), w=w, r=int(round(2*s)))
    # Top binding notches
    for bx in (10, 16, 22):
        rect_fill(im, int(round(bx*s)) - 1, int(round(2*s)), int(round(bx*s)), int(round(6*s)))
    # 3 checklist lines
    for ly in (11, 17, 23):
        y = int(round(ly*s))
        rect_fill(im, int(round(9*s)), y, int(round(10.5*s)), y + 1)
        rect_fill(im, int(round(13*s)), y, int(round(22.5*s)), y + 1)
    return im


def draw_wallpaper(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    rect_outline(im, int(round(3*s)), int(round(5*s)), int(round(28*s)), int(round(26*s)), w=w, r=int(round(2*s)))
    # Sun circle top-left
    circle_outline(im, 10*s, 11.5*s, 2.5*s, w=w)
    # Mountain peaks
    thick_line(im, 5*s, 24*s, 13*s, 16*s, w=w)
    thick_line(im, 13*s, 16*s, 18*s, 21*s, w=w)
    thick_line(im, 16*s, 19*s, 21.5*s, 13.5*s, w=w)
    thick_line(im, 21.5*s, 13.5*s, 27*s, 24*s, w=w)
    return im


def draw_app_mgr(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    r = int(round(2*s))
    gap = int(round(3*s))
    pad = int(round(4*s))
    mid_l = n // 2 - gap // 2 - 1
    mid_r = n // 2 + (gap + 1) // 2
    rect_outline(im, pad, pad, mid_l, mid_l, w=w, r=r)
    rect_outline(im, mid_r, pad, n - 1 - pad, mid_l, w=w, r=r)
    rect_outline(im, pad, mid_r, mid_l, n - 1 - pad, w=w, r=r)
    rect_outline(im, mid_r, mid_r, n - 1 - pad, n - 1 - pad, w=w, r=r)
    return im


def draw_pomodoro(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    cx, cy = (n - 1) / 2.0, 17.5 * s
    # Tomato body (slightly wider ellipse / circle)
    circle_outline(im, cx, cy, 9.8*s, w=w)
    # Stem & leaves on top
    thick_line(im, cx, 7.5*s, cx, 3.5*s, w=w)
    thick_line(im, cx, 7.5*s, cx - 5*s, 5.5*s, w=w)
    thick_line(im, cx, 7.5*s, cx + 5*s, 5.5*s, w=w)
    # Timer hand inside
    thick_line(im, cx, cy, cx, cy - 4.8*s, w=w)
    thick_line(im, cx, cy, cx + 4.2*s, cy, w=w)
    return im


def draw_storage(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    # SD card polygon with notched corner
    x0, y0, x1, y1 = int(round(6*s)), int(round(3*s)), int(round(25*s)), int(round(28*s))
    cut = int(round(6*s))
    thick_line(im, x0, y0, x1 - cut, y0, w=w)
    thick_line(im, x1 - cut, y0, x1, y0 + cut, w=w)
    thick_line(im, x1, y0 + cut, x1, y1, w=w)
    thick_line(im, x1, y1, x0, y1, w=w)
    thick_line(im, x0, y1, x0, y0, w=w)
    # Contact pins
    for px_x in (10, 14, 18):
        rect_fill(im, int(round(px_x*s)), int(round(7*s)), int(round(px_x*s)) + 1, int(round(13*s)))
    # Bottom label line
    rect_fill(im, int(round(10*s)), int(round(21*s)), int(round(21*s)), int(round(22.5*s)))
    return im


def draw_fav(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    cx, cy = (n - 1) / 2.0, 16.5 * s
    pts = []
    for i in range(10):
        ang = math.radians(-90 + i * 36)
        r = (12.0 if i % 2 == 0 else 5.2) * s
        pts.append((cx + r * math.cos(ang), cy + r * math.sin(ang)))
    for i in range(10):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % 10]
        thick_line(im, x0, y0, x1, y1, w=w)
    return im


def draw_bbk(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    # Top screen clamshell
    rect_outline(im, int(round(4*s)), int(round(4*s)), int(round(27*s)), int(round(16*s)), w=w, r=int(round(2*s)))
    # Screen text line
    rect_fill(im, int(round(8*s)), int(round(9*s)), int(round(19*s)), int(round(10.5*s)))
    # Bottom keyboard deck
    rect_outline(im, int(round(3*s)), int(round(17*s)), int(round(28*s)), int(round(27*s)), w=w, r=int(round(2*s)))
    for kx in (7, 12, 17, 22):
        rect_fill(im, int(round(kx*s)), int(round(21*s)), int(round(kx*s)) + 2, int(round(22.5*s)))
    return im


def draw_wifiprobe(n):
    im = make_canvas(n)
    s = n / 32.0
    w = 2
    cx, cy = (n - 1) / 2.0, 24.5 * s
    for rad in (16.5, 11.0, 5.8):
        arc_outline(im, cx, cy, rad * s, -135, -45, w=w)
    circle_fill(im, cx, cy - 0.5*s, 2.0*s)
    return im


ICONS = [
    ("radio",         "ICON_RADIO_CUSTOM", draw_radio),
    ("weather_clock", "ICON_WEATHER_CLOCK", draw_weather_clock),
    ("book",          "ICON_BOOK",          draw_book),
    ("mp3",           "ICON_MP3",           draw_mp3),
    ("gamepad",       "ICON_GAMEPAD",       draw_gamepad),
    ("games",         "ICON_GAMES",         draw_games),
    ("settings",      "ICON_SETTINGS",      draw_settings),
    ("alarm",         "ICON_ALARM",         draw_alarm),
    ("memo",          "ICON_MEMO",          draw_memo),
    ("wallpaper",     "ICON_WALLPAPER",     draw_wallpaper),
    ("app_mgr",       "ICON_APP_MGR",       draw_app_mgr),
    ("pomodoro",      "ICON_POMODORO",      draw_pomodoro),
    ("storage",       "ICON_STORAGE",       draw_storage),
    ("fav",           "ICON_FAV",           draw_fav),
    ("bbk",           "ICON_BBK",           draw_bbk),
    ("wifiprobe",     "ICON_WIFIPROBE",     draw_wifiprobe),
]


def pack_bits(im):
    w, h = im.size
    stride = (w + 7) // 8
    out = bytearray(stride * h)
    for y in range(h):
        for x in range(w):
            if im.getpixel((x, y)):
                out[y * stride + x // 8] |= 0x80 >> (x % 8)
    return bytes(out)


def fmt_array(data):
    chunks = [",".join(f"0x{b:02x}" for b in data[i:i+16]) for i in range(0, len(data), 16)]
    return ",\n    ".join(chunks)


def main():
    lines = [
        "#pragma once",
        "// Auto-generated by tools/generate_home_dial_icons.py",
        "// Crisp 2px bold-outline 1-bit home dial icons (32x32 focus + 24x24 wheel).",
        "#include <stdint.h>",
        "#include <string.h>",
        '#include "icons_main_enum.h"',
        "",
        "typedef struct {",
        "    const char *app_id;",
        "    int icon_idx;",
        "    const uint8_t *bits32;",
        "    const uint8_t *bits24;",
        "} home_dial_icon_t;",
        "",
    ]

    rendered = []
    for app_id, enum_name, fn in ICONS:
        im32 = fn(32)
        im24 = fn(24)
        rendered.append((app_id, im32, im24))
        b32 = pack_bits(im32)
        b24 = pack_bits(im24)
        lines.append(f"static const uint8_t kHomeDialIcon32_{app_id}[{len(b32)}] = {{")
        lines.append(f"    {fmt_array(b32)}")
        lines.append("};")
        lines.append(f"static const uint8_t kHomeDialIcon24_{app_id}[{len(b24)}] = {{")
        lines.append(f"    {fmt_array(b24)}")
        lines.append("};")

    lines.append("")
    lines.append("static inline const uint8_t *home_dial_icon_lookup(const char *app_id, int icon_idx, int side) {")
    lines.append("    static const home_dial_icon_t kTable[] = {")
    for app_id, enum_name, _ in ICONS:
        idx_expr = "-1" if enum_name == "ICON_RADIO_CUSTOM" else enum_name
        lines.append(f'        {{"{app_id}", {idx_expr}, kHomeDialIcon32_{app_id}, kHomeDialIcon24_{app_id}}},')
    lines.append("    };")
    lines.append("    if (app_id && app_id[0]) {")
    lines.append("        for (size_t i = 0; i < sizeof(kTable)/sizeof(kTable[0]); ++i) {")
    lines.append("            if (!strcmp(kTable[i].app_id, app_id))")
    lines.append("                return side >= 28 ? kTable[i].bits32 : kTable[i].bits24;")
    lines.append("        }")
    lines.append("    }")
    lines.append("    for (size_t i = 0; i < sizeof(kTable)/sizeof(kTable[0]); ++i) {")
    lines.append("        if (kTable[i].icon_idx >= 0 && kTable[i].icon_idx == icon_idx)")
    lines.append("            return side >= 28 ? kTable[i].bits32 : kTable[i].bits24;")
    lines.append("    }")
    lines.append("    return NULL;")
    lines.append("}")
    lines.append("")

    OUT_HEADER.write_text("\n".join(lines), encoding="utf-8")
    print(f"Wrote {OUT_HEADER} ({len(ICONS)} icons)")

    # Build a 3x zoomed contact sheet (normal 32, inverted 32, normal 24, inverted 24)
    cols = 4
    rows = (len(rendered) + cols - 1) // cols
    cell_w, cell_h = 260, 140
    sheet = Image.new("RGB", (cols * cell_w + 20, rows * cell_h + 20), (245, 245, 245))
    d = ImageDraw.Draw(sheet)

    def paste_box(im1, cx, cy, box_px, invert):
        scale = 2
        bw = box_px * scale
        x0, y0 = cx - bw // 2, cy - bw // 2
        bg = (0, 0, 0) if invert else (255, 255, 255)
        fg = (255, 255, 255) if invert else (0, 0, 0)
        d.rounded_rectangle([x0, y0, x0 + bw - 1, y0 + bw - 1], radius=6 * scale, fill=bg, outline=(0, 0, 0), width=scale)
        n = im1.size[0]
        ix0, iy0 = cx - (n * scale) // 2, cy - (n * scale) // 2
        for yy in range(n):
            for xx in range(n):
                if im1.getpixel((xx, yy)):
                    d.rectangle([ix0 + xx*scale, iy0 + yy*scale, ix0 + (xx+1)*scale - 1, iy0 + (yy+1)*scale - 1], fill=fg)

    for idx, (app_id, im32, im24) in enumerate(rendered):
        r, c = divmod(idx, cols)
        ox, oy = 10 + c * cell_w, 10 + r * cell_h
        d.rectangle([ox + 4, oy + 4, ox + cell_w - 4, oy + cell_h - 4], fill=(255, 255, 255), outline=(210, 210, 210))
        d.text((ox + 12, oy + 8), app_id, fill=(0, 0, 0))
        paste_box(im32, ox + 60, oy + 76, 46, True)
        paste_box(im32, ox + 158, oy + 76, 46, False)
        paste_box(im24, ox + 225, oy + 52, 32, False)
        paste_box(im24, ox + 225, oy + 106, 28, False)

    OUT_SHEET.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(OUT_SHEET)
    print(f"Wrote {OUT_SHEET}")


if __name__ == "__main__":
    main()
