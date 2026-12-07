"""Draw the original Calendar Showcase background and pack pixels for the TFT."""
import argparse
import struct
from pathlib import Path

from PIL import Image, ImageDraw

WEB = Path(__file__).resolve().parents[1] / "main/boards/anime-companion-s3/web"


def scenery(night):
    sky = "#10132e" if night else "#83cfff"
    panel = "#211b3b" if night else "#f4f0ff"
    trim = "#ad89db" if night else "#9769bf"
    shadow = "#0a0b1b" if night else "#554670"
    wood = "#563855" if night else "#98709c"
    cloud = "#373656" if night else "#e8faff"
    leaf = "#47796d" if night else "#409879"
    light_leaf = "#72a987" if night else "#8ed89c"
    im = Image.new("RGB", (160, 240), sky)
    d = ImageDraw.Draw(im)
    rect, line, poly = d.rectangle, d.line, d.polygon
    rect((0, 6, 159, 191), outline=shadow, width=3)
    rect((4, 9, 155, 188), outline=trim, width=2)
    rect((7, 12, 152, 185), outline=cloud)
    rect((78, 12, 81, 191), fill=trim)
    rect((7, 76, 152, 80), fill=trim)

    def cross(x, y, color):
        rect((x-2, y, x+2, y), fill=color)
        rect((x, y-2, x, y+2), fill=color)

    if night:
        d.ellipse((121, 4, 137, 21), fill="#f8e7aa")
        d.ellipse((126, 1, 139, 16), fill=sky)
        for x, y in [(16,8),(34,11),(55,4),(89,10),(104,6),(9,116),(151,120),(11,154),(145,161)]:
            cross(x, y, "#e2cfff")
    else:
        d.ellipse((119, 2, 135, 17), fill="#ffdf83")
        for x, y in [(15, 7), (48, 6), (91, 10), (141, 11), (4, 119), (147, 151)]:
            rect((x-5, y+2, x+9, y+4), fill=cloud)
            rect((x, y, x+5, y+3), fill=cloud)
    hills = "#31334e" if night else "#73b4c2"
    poly([(6,181),(25,162),(42,174),(57,157),(77,177),(109,163),(128,178),(152,158),
          (152,198),(6,198)], fill=hills)
    rect((0, 185, 159, 191), fill=leaf)
    rect((0, 192, 159, 194), fill=shadow)

    def frame(top, bottom):
        d.rounded_rectangle((8, top+2, 152, bottom+2), 6, fill=shadow)
        d.rounded_rectangle((7, top, 151, bottom), 6, fill=trim, outline=shadow)
        d.rounded_rectangle((10, top+3, 148, bottom-3), 4, fill=panel)
        for x in (12, 146):
            rect((x, top+5, x+1, top+6), fill=trim)
            rect((x, bottom-6, x+1, bottom-5), fill=trim)

    frame(15, 76)
    frame(82, 186)

    rect((0, 195, 159, 238), fill=wood)
    rect((0, 195, 159, 197), fill=trim)
    rect((0, 231, 159, 233), fill=shadow)
    rect((0, 234, 159, 236), fill=trim)
    rect((0, 237, 159, 239), fill=shadow)
    for x, y, w in [(1,203,13),(29,198,9),(68,200,18),(103,199,10),(135,204,22),(8,225,15),(119,228,17)]:
        rect((x,y,x+w,y), fill=shadow)
    d.rounded_rectangle((27, 213, 131, 229), 6, fill=trim, outline=shadow)

    def pot(x, y, flip):
        for dx in (-6,-3,1,4,7):
            line((x, y, x+dx, y-abs(dx)-5), fill=leaf, width=2)
            poly([(x+dx-3,y-abs(dx)-5),(x+dx,y-abs(dx)-9),
                  (x+dx+3,y-abs(dx)-7),(x+dx+1,y-abs(dx)-4)],fill=light_leaf)
        color = "#6d5490" if night else ("#a771c7" if flip else "#dd978b")
        poly([(x-6,y),(x+6,y),(x+4,y+10),(x-4,y+10)], fill=color, outline=shadow)
        rect((x-7,y-1,x+7,y+1), fill=color, outline=shadow)

    pot(13, 199, False)
    pot(146, 202, True)
    for x, y, w, color in [(115,223,31,"#7557a1"),(118,217,26,"#649899"),(121,211,24,"#b17b9d")]:
        rect((x,y,x+w,y+5),fill=color,outline=shadow)
        rect((x+4,y+2,x+w-2,y+3),fill="#b9a0b3" if night else "#f3d3dd")
        rect((x+2,y+1,x+3,y+4),fill=trim)

    def cat(x, y, coat, shade, blush):
        d.ellipse((x+9,y-1,x+41,y+20), fill=coat, outline=shadow)
        d.ellipse((x+15,y+12,x+43,y+20), fill=shade, outline=shadow)
        d.ellipse((x+20,y+10,x+43,y+17), fill=coat)
        poly([(x,y+4),(x+1,y-6),(x+7,y-2),(x+13,y-2),(x+19,y-7),
              (x+22,y+1),(x+24,y+10),(x+20,y+16),(x+3,y+16),(x-2,y+11)],
             fill=coat, outline=shadow)
        poly([(x+2,y),(x+2,y-4),(x+6,y-1)], fill=blush)
        poly([(x+15,y-1),(x+18,y-4),(x+20,y+2)], fill=blush)
        line((x+3,y+6,x+6,y+8,x+8,y+6), fill=shadow)
        line((x+13,y+6,x+15,y+8,x+18,y+6), fill=shadow)
        rect((x+10,y+9,x+11,y+10),fill=blush)
        rect((x+2,y+10,x+4,y+10),fill=shade)
        rect((x+17,y+10,x+19,y+10),fill=shade)
        for i in (26,31,36):
            line((x+i,y+1,x+i+1,y+5), fill=shade, width=2)
        d.rounded_rectangle((x+5,y+14,x+16,y+19),2, fill=coat, outline=shadow)

    cat(36, 207, "#c2a99b" if night else "#ffe1b8", "#a17a72" if night else "#dfa477", "#da94aa")
    cat(77, 211, "#a299c1" if night else "#ece2f8", "#756892" if night else "#b4a6d2", "#cc88b3")
    for x, y in [(31,198),(73,194),(112,204)]:
        cross(x, y, "#b6a7ed" if night else "#f5e2ff")
    return im.resize((320, 480), Image.Resampling.NEAREST)


def packed(im):
    pixels = im.get_flattened_data() if hasattr(im, "get_flattened_data") else im.getdata()
    return b"".join(struct.pack("<H", (r >> 3) << 11 | (g >> 2) << 5 | b >> 3)
                    for r, g, b in pixels)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    for theme in ("day", "night"):
        art = scenery(theme == "night")
        png = WEB / f"calendar-{theme}.png"
        raw = png.with_suffix(".rgb565")
        payload = packed(art)
        if args.check:
            with Image.open(png) as stored:
                if stored.size != art.size or stored.convert("RGB").tobytes() != art.tobytes():
                    raise ValueError(f"{png.name} differs from the artwork")
            if raw.read_bytes() != payload:
                raise ValueError(f"{raw.name} differs from the TFT artwork")
        else:
            art.save(png, optimize=True)
            raw.write_bytes(payload)


if __name__ == "__main__":
    main()
