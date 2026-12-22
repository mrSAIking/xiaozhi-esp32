"""Compile the supplied timer PNG into flash-resident RGB565 and coverage tables."""
from pathlib import Path
import sys
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'character/timer/reading-nook.png'
W, H = 43, 60
SCALE = 6
# Rounded centerlines in a 43 x 60 digit cell. 0, 1 and : come from the reference.
STROKES = {
    2: [[(9,16),(12,12),(17,9),(23,9),(29,11),(33,15),(34,20),(32,25),(28,30),(8,50),(35,50)]],
    3: [[(9,13),(14,10),(20,9),(26,9),(31,12),(33,17),(32,22),(28,26),(19,29),
         (26,30),(32,34),(34,39),(33,45),(29,49),(23,51),(16,51),(10,48),(8,46)]],
    4: [[(17,9),(7,35),(36,35)], [(30,17),(30,51)]],
    5: [[(33,9),(12,9),(10,28),(18,26),(25,26),(31,29),(34,34),(34,41),(31,47),
         (26,50),(20,51),(14,50),(8,46)]],
    6: [[(30,10),(23,10),(17,13),(12,19),(9,26),(8,36),(10,44),(15,49),(21,51),
         (28,50),(33,46),(35,40),(34,34),(30,29),(24,27),(17,28),(11,32),(9,36)]],
    7: [[(8,10),(35,10),(15,51)]],
    8: [[(21,29),(14,27),(10,22),(10,16),(14,11),(21,9),(28,10),(33,15),(33,22),
         (29,27),(21,29),(13,32),(9,37),(9,44),(14,49),(21,51),(29,49),(34,44),
         (34,37),(30,32),(21,29)]],
    9: [[(13,50),(20,50),(26,47),(31,41),(34,34),(35,24),(33,16),(28,11),(22,9),
         (15,10),(10,14),(8,20),(9,26),(13,31),(19,33),(26,32),(32,28),(34,24)]],
}


def glyph(index, art):
    if index in (0, 1, 10):
        left, width = {0:(87,43), 1:(30,27), 10:(64,18)}[index]
        for y in range(112,172):
            for x in range(W):
                col = x - (W-width)//2
                red = art.getpixel((left+col,y))[0] if 0 <= col < width else 255
                yield max(0,min(255,round((243-red)*255/186)))
        return
    mask = Image.new('L',(W*SCALE,H*SCALE))
    draw = ImageDraw.Draw(mask)
    radius = (6 if index == 8 else 7)*SCALE
    for path in STROKES[index]:
        points = [(x*SCALE,y*SCALE) for x,y in path]
        draw.line(points,fill=255,width=2*radius,joint='curve')
        for x,y in points:
            draw.ellipse((x-radius,y-radius,x+radius-1,y+radius-1),fill=255)
    yield from mask.resize((W,H), Image.Resampling.LANCZOS).tobytes()


def footer(art):
    draw = ImageDraw.Draw(art)
    font = ImageFont.load_default(size=12)
    text = "Press BOOT to cancel the timer"
    left, top, right, bottom = draw.textbbox((0,0), text, font=font)
    draw.text(((320-left-right)//2, 460-(top+bottom)//2), text, fill="#77538F", font=font)


def pack(output):
    with Image.open(SOURCE) as source:
        assert source.size == (1024,1536)
        art = source.convert('RGB').resize((320,480),Image.Resampling.LANCZOS)
    footer(art)
    pixels = []
    for y in range(480):
        for x in range(320):
            r,g,b = art.getpixel((x,y))
            # Reconstruct only the static time area from its pastel margins.
            if 112 <= y < 172 and 28 <= x < 294:
                a,c = art.getpixel((x,111)),art.getpixel((x,172))
                r,g,b = ((lo*(172-y)+hi*(y-111)+30)//61 for lo,hi in zip(a,c))
            pixels.append(((r>>3)<<11)|((g>>2)<<5)|(b>>3))
    with output.open('w', encoding='ascii') as out:
        print('#pragma once\n#include <cstdint>\nnamespace aura::timer::art {',file=out)
        print('alignas(16) inline constexpr uint16_t background[153600] = {',file=out)
        for i in range(0,len(pixels),32):
            print(','.join(map(str,pixels[i:i+32]))+',',file=out)
        print('};\ninline constexpr uint8_t glyphs[11][2580] = {',file=out)
        for i in range(11):
            print('{'+','.join(map(str,glyph(i,art)))+'},',file=out)
        print('};\n}',file=out)


if __name__ == '__main__':
    pack(Path(sys.argv[1]))
