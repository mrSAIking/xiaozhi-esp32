"""Restore the supplied calendar artwork and generate TFT and dashboard assets."""
import argparse
import gzip
import json
import re
from pathlib import Path
from struct import pack

from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "character/calendar"
WEB = ROOT / "main/boards/anime-companion-s3/web"
DESIGN = json.loads((SOURCE / "design.json").read_text(encoding="utf-8"))


def restore_reference():
    # Rectify the photographed screen and soften its vertical pixel-grid pattern.
    source = Image.open(SOURCE / "reference.png").convert("RGB").filter(ImageFilter.MedianFilter(3))
    screen = source.transform((508, 772), Image.Transform.QUAD,
                              (2, 7, 2, 779, 507, 779, 507, 15), Image.Resampling.BICUBIC)
    photo = Image.new("RGB", (160, 240))
    photo.paste(screen.crop((0, 0, 508, 620)).resize((160, 192), Image.Resampling.LANCZOS))
    # Keep the shelf and illustration at their original aspect ratio.
    photo.paste(screen.crop((0, 620, 508, 772)).resize((160, 48), Image.Resampling.LANCZOS), (0, 192))
    return photo.resize((320, 480), Image.Resampling.NEAREST)


def relight(im, night):
    data = im.load()
    for y in range(im.height):
        for x in range(im.width):
            r, g, b = data[x, y]
            # Handle the open blue sky separately from the cool character line art.
            sky = y < 433 and b >= 135 and b - r >= 68 and b - g >= 16 and r < 120
            if sky:
                if night:
                    rgb = (17 + r // 6, 20 + g // 18, 49 + b // 10)
                else:
                    rgb = (r, min(255, g + 25), b)
            elif night:
                # Keep silhouettes and calico patches while lowering their lit values.
                luminance = (r * 2 + g * 5 + b) // 8
                if y < 412 and b > 180 and min(r, g, b) > 100:
                    rgb = (20 + r // 5, 17 + g // 6, 39 + b // 4)
                else:
                    rgb = (13 + r * 47 // 100, 9 + g * 44 // 100,
                           26 + b * 45 // 100 + luminance // 12)
            else:
                rgb = (r, g, b)
            data[x, y] = tuple(max(0, min(255, c)) for c in rgb)


def star(draw, x, y, color):
    draw.rectangle((x - 4, y, x + 4, y + 1), fill=color)
    draw.rectangle((x, y - 4, x + 1, y + 4), fill=color)


def sprite(draw, x, y, rows, colors, scale=2):
    for row, line in enumerate(rows):
        for col, char in enumerate(line):
            if char in colors:
                xx, yy = x + col * scale, y + row * scale
                draw.rectangle((xx, yy, xx + scale - 1, yy + scale - 1), fill=colors[char])


FLOWER = (".PP.PP.", "PPPPPPP", ".PPYPP.", "PPYYYPP", ".PPYPP.", "..PPP..")
HEART = (".PP.PP.", "PPPPPPP", "PPPPPPP", ".PPPPP.", "..PPP..", "...P...")
MOON = ("....YYY..", "..YYY....", ".YYY.....", "YYY......", "YYY......",
        "YYYY.....", ".YYYY...Y", "..YYYYYYY", "....YYY..")


def artwork(night):
    im = restore_reference()
    relight(im, night)
    draw = ImageDraw.Draw(im)
    pal = DESIGN["palettes"][int(night)]
    rects = DESIGN["rectangles"]

    # Patch the old photographed card edges before drawing the clean cards.
    for key in ("Clock", "Month"):
        x, y, w, h = rects[key]
        for top in (y - 1, y + h - 4):
            for edge, sample in ((x - 1, x - 3), (x + w - 4, x + w + 3)):
                column = im.crop((sample, top, sample + 1, top + 6))
                im.paste(column.resize((6, 6), Image.Resampling.NEAREST), (edge, top))

    # New inset trims follow the original frame and leave the foreground intact.
    frame, liner = ("#574080", "#a780b9") if night else ("#9053b7", "#e9b9f3")
    for x in (1, 316):
        draw.rectangle((x, 0, x + 2, 479), fill=frame)
    draw.rectangle((4, 5, 5, 467), fill=liner)
    draw.rectangle((314, 5, 315, 467), fill=liner)
    draw.rectangle((51, 0, 319, 2), fill=frame)
    draw.rectangle((55, 4, 313, 5), fill=liner)
    shelf, shelf_light = ("#503252", "#8265a0") if night else ("#b771ac", "#f3b2d5")
    draw.rectangle((6, 468, 313, 470), fill=shelf_light)
    draw.rectangle((6, 471, 313, 475), fill=shelf)
    draw.rectangle((0, 477, 319, 479), fill=frame)
    draw.rectangle((4, 473, 315, 474), fill=liner)
    for x, y in ((214, 419), (210, 435), (207, 450)):
        sprite(draw, x, y, (".P.P.", "PPPPP", ".PPP.", "..P.."),
               {"P": "#d2a8bf" if night else "#ffddf2"}, scale=1)

    if night:
        sprite(draw, 291, 13, MOON, {"Y": "#fff0bd"})
        for x, y in ((11, 199), (25, 365), (18, 271), (301, 156), (307, 233), (303, 308), (251, 11)):
            star(draw, x, y, pal["Sparkle"])
    else:
        for x, y in ((20, 196), (304, 164), (300, 343), (213, 12)):
            star(draw, x, y, pal["Sparkle"])
    for x, y in ((14, 37), (5, 114), (19, 373), (297, 372)):
        sprite(draw, x, y, FLOWER, {"P": pal["Flower"], "Y": "#f9d075" if not night else "#c8a96c"})

    def box(rect):
        x, y, w, h = rect
        return x, y, x + w - 1, y + h - 1

    for key in ("Clock", "Month"):
        x, y, w, h = rects[key]
        draw.rounded_rectangle(box((x+2, y+2, w, h)), 5, fill=pal["Outline"])
        draw.rounded_rectangle(box(rects[key]), 6, fill=pal["Rim"], outline=pal["Outline"], width=2)
        draw.rounded_rectangle(box((x+4, y+4, w-8, h-8)), 3, fill=pal[key], outline=pal["High"])

    draw.rounded_rectangle(box((73, 150, 176, 26)), 5, fill=pal["Date"])
    draw.rounded_rectangle(box((47, 203, 233, 27)), 3, fill=pal["Header"])
    draw.rectangle(box(rects["WeekStrip"]), fill=pal["Week"])
    for x in (53, 258):
        sprite(draw, x, 44, FLOWER, {"P": pal["Flower"], "Y": "#e9b965"})
        sprite(draw, x, 157, HEART, {"P": pal["Flower"]})
    return im


def encode(im):
    # The web renderer starts from the exact colors expanded by the TFT preview.
    raw, expanded = bytearray(), bytearray()
    for r, g, b in (im.get_flattened_data() if hasattr(im, "get_flattened_data") else im.getdata()):
        r, g, b = r >> 3, g >> 2, b >> 3
        raw += pack("<H", r << 11 | g << 5 | b)
        expanded += bytes(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))
    return bytes(raw), Image.frombytes("RGB", im.size, bytes(expanded))


def header():
    d = DESIGN
    fields = list(d["palettes"][0])
    out = [
        "// Generated by scripts/aura_calendar_art.py from character/calendar/design.json.",
        "#pragma once", "", "#include <cstdint>", "", "namespace aura::calendar {",
        "struct Rect { int x, y, w, h; };",
        "struct Theme { uint32_t " + ", ".join(fields) + "; };",
    ]
    for name, rect in d["rectangles"].items():
        out.append(f'inline constexpr Rect k{name}{{{", ".join(map(str, rect))}}};')
    for name, key in (("DigitScale", "digit_scale"), ("Columns", "columns"), ("Rows", "rows"),
                      ("CellWidth", "cell_width"), ("CellHeight", "cell_height")):
        out.append(f"inline constexpr int k{name} = {d[key]};")
    out += [
        "inline constexpr int kDigitX[] = {" + ", ".join(map(str, d["digit_x"])) + "};",
        f'inline constexpr char kAlphabet[] = "{d["alphabet"]}";',
        "inline constexpr Theme kThemes[] = {",
        *("    {" + ", ".join("0x" + t[k][1:] for k in fields) + "}," for t in d["palettes"]),
        "};",
    ]
    for field, key in (("Weekdays", "weekdays"), ("Months", "months")):
        out.append(f"inline constexpr const char* k{field}[] = " +
                   "{" + ", ".join(json.dumps(item) for item in d[key]) + "};")
    for field, key in (("Glyphs", "text_rows"), ("BigGlyphs", "digits")):
        rows = d[key]
        out.append(f"inline constexpr uint8_t k{field}[][{len(rows[0])}] = {{")
        out += ["    {" + ", ".join(map(str, row)) + "}," for row in rows]
        out.append("};")
    out += ["}  // namespace aura::calendar", ""]
    return "\n".join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    for theme in ("day", "night"):
        payload, preview = encode(artwork(theme == "night"))
        path = WEB / f"calendar-{theme}.png"
        packed = path.with_suffix(".rgb565")
        if args.check:
            with Image.open(path) as actual:
                if actual.size != preview.size or actual.convert("RGB").tobytes() != preview.tobytes():
                    raise ValueError(f"{path.name} differs from the source artwork")
            if packed.read_bytes() != payload:
                raise ValueError(f"{packed.name} differs from the TFT artwork")
        else:
            preview.save(path, optimize=True)
            packed.write_bytes(payload)

    portal = WEB / "portal.html"
    current = portal.read_text(encoding="utf-8")
    spec = "const calendarDesign = " + json.dumps(DESIGN, separators=(",", ":")) + ";"
    after, count = re.subn(r"^const calendarDesign = .*$", lambda _: spec, current, flags=re.M)
    if count != 1:
        raise ValueError("Missing dashboard calendar design declaration")
    generated = WEB.parent / "calendar_design.h"
    compressed = WEB / "aura_portal.html.gz"
    if args.check:
        if generated.read_text(encoding="ascii") != header() or current != after:
            raise ValueError("Calendar geometry and font data disagree")
        if gzip.decompress(compressed.read_bytes()) != current.encode("utf-8"):
            raise ValueError("Compressed dashboard is out of date")
    else:
        generated.write_text(header(), encoding="ascii", newline="\n")
        portal.write_text(after, encoding="utf-8", newline="\n")
        compressed.write_bytes(gzip.compress(after.encode("utf-8"), compresslevel=9, mtime=0))


if __name__ == "__main__":
    main()
