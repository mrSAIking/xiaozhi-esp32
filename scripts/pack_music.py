"""Offline RGB565/Inter packer. Firmware and CI use the checked-in output.
Run with the Evening Player PNG, Purple Aura Futuristic Logo PNG, Inter variable TTF.
Requires ffmpeg, Pillow, numpy and uharfbuzz only when regenerating assets.
"""
import argparse
import hashlib
from pathlib import Path
import struct
import subprocess

import numpy as np
from PIL import Image, ImageFont


def scaled(path, w, h):
    data = subprocess.check_output(['ffmpeg', '-v', 'error', '-i', str(path),
        '-vf', f'scale={w}:{h}:flags=lanczos+accurate_rnd', '-frames:v', '1',
        '-pix_fmt', 'rgb24', '-f', 'rawvideo', '-'])
    return np.frombuffer(data, np.uint8).reshape(h,w,3)


def rgb565(rgb):
    r,g,b = np.moveaxis(rgb.astype(np.uint16), 2, 0)
    return (((r>>3)<<11) | ((g>>2)<<5) | (b>>3)).astype('<u2').tobytes()


def logo_tile(path):
    # Pillow resizes RGBA in premultiplied space. Flatten before quantizing.
    with Image.open(path) as source:
        logo = source.convert('RGBA').resize((138, 46), Image.Resampling.LANCZOS)
    background = Image.new('RGBA', logo.size, '#0a0612')
    return np.asarray(Image.alpha_composite(background, logo).convert('RGB'))


def font(size, weight, chars):
    import uharfbuzz as hb
    ft = ImageFont.truetype(str(args.font),size)
    ft.set_variation_by_axes([14,weight])
    font = hb.Font(hb.Face(args.font.read_bytes()))
    font.scale = size*64,size*64
    font.set_variations({'wght':weight,'opsz':14})

    def advance(text):
        buf=hb.Buffer()
        buf.add_str(text.replace(chr(133),chr(0x2026)))
        buf.guess_segment_properties()
        hb.shape(font,buf,{'liga':False,'calt':False})
        return sum(p.x_advance for p in buf.glyph_positions)

    table = bytearray(224*8)
    masks = bytearray()
    kern = bytearray()
    chars = sorted(set(chars))
    advances = {c:advance(c) for c in chars}
    for c in chars:
        mask,(x,y) = ft.getmask2(chr(0x2026) if ord(c)==133 else c,mode='L',anchor='ls')
        w,h = mask.size
        struct.pack_into('<HBBbbH',table,(ord(c)-32)*8,len(masks),w,h,x,y,advances[c])
        alpha = [(v+8)//17 for v in bytes(mask)] + [0]
        masks.extend(a | b<<4 for a,b in zip(alpha[::2],alpha[1::2]))
        if c.isascii() and c.isalpha():
            for d in chars:
                if not d.isascii(): continue
                delta=advance(c+d)-advances[c]-advances[d]
                if abs(delta)>=8:
                    kern.extend(struct.pack('<BBb',ord(c),ord(d),round(delta/4)))
    return table+struct.pack('<H',len(kern)//3)+kern+masks


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ['reference','logo','font']:
        parser.add_argument(name,type=Path)
    args=parser.parse_args()
    for src in vars(args).values():
        print(src.name,hashlib.sha256(src.read_bytes()).hexdigest())
    ref=scaled(args.reference,320,480)
    # The only full-resolution disc. Small corner, speaker and dot tiles come
    # from text-free regions. The wordmark uses the original 3:1 logo.
    tiles=[ref[63:273,53:263],logo_tile(args.logo),
           ref[:64,:92],ref[452:,222:],ref[394:413,231:258],ref[395:412,24:41]]
    latin=''.join(chr(i) for i in [*range(32,127),133,*range(161,256)])
    data=bytearray(b'AURAMUS1'+bytes(44))
    for i,tile in enumerate(tiles):
        struct.pack_into('<I',data,8+4*i,len(data))
        data.extend(rgb565(tile))
    for i,(size,weight,chars) in enumerate([
            (21,700,latin),(15,400,latin),(13,400,'0123456789:-?'),
            (15,550,'PlayingPausedBufferingConnectingStoppingIdleErrorCompleted0123456789% ?'),
            (11,400,'Press BOOT or say wake word to stop?')]):
        struct.pack_into('<I',data,32+4*i,len(data))
        data.extend(font(size,weight,chars))
    print('Application flash bytes',len(data))
    (Path(__file__).resolve().parents[1]/'character/music/player.bin').write_bytes(data)
