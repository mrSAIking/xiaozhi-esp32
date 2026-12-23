"""Encode the exact 320x480 production-rendered RGB565 frames, without redrawing labels."""
import sys
from pathlib import Path
import numpy as np
from PIL import Image

target = Path(sys.argv[2])
target.mkdir(exist_ok=True,parents=True)
frames = np.memmap(sys.argv[1],dtype='<u2',mode='r').reshape(104,480,320)


def decode(frame):
    words = frame.astype(np.uint32)
    rgb = np.stack([(words>>11)*255//31, ((words>>5)&63)*255//63, (words&31)*255//31], -1)
    return Image.fromarray(rgb.astype('uint8'))


for i, name in enumerate(['preview', 'long', 'paused', 'aligned']):
    image = decode(frames[i])
    image.save(target / f'music-player-{name}.png')
    if not i:
        image.crop((84, 3, 236, 57)).resize((912, 324), Image.Resampling.NEAREST).save(
            target / 'music-player-logo.png')
        image.crop((0,280,320,460)).resize((1280,720), Image.Resampling.NEAREST).save(
            target / 'music-player-type.png')
palette = decode(frames[4]).quantize(colors=256)
animation = [decode(frame).quantize(palette=palette,dither=Image.Dither.NONE)
             for frame in frames[4:]]
animation[0].save(target/'music-player.gif',save_all=True,append_images=animation[1:],
                  duration=200,loop=0,optimize=False)
