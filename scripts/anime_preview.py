"""Encode nine seconds of desktop poses from the production C++ rasterizer."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

import numpy as np
from PIL import Image, ImageDraw, ImageFont

def generate(exe, bank, target, mode, scenario="default", still=None):
    manifest = json.loads((bank / "manifest.json").read_text())
    coords = []
    for group, state in (("eyes", "open"), ("mouth", "closed")):
        patch = manifest["frames"][group][state]
        coords.extend(str(patch[k]) for k in ("x", "y", "width", "height"))
    with tempfile.TemporaryDirectory() as tmp:
        raw = Path(tmp) / "poses.rgb565"
        subprocess.run([exe, bank, str(mode), *coords, raw, scenario], check=True)
        frames = []
        with raw.open("rb") as stream:
            while data := stream.read(320 * 480 * 2):
                v = np.frombuffer(data, dtype="<u2").reshape(480, 320).astype(np.uint32)
                rgb = np.stack(((v >> 11)*255//31, ((v >> 5)&63)*255//63, (v&31)*255//31), axis=-1)
                im = Image.fromarray(rgb.astype(np.uint8))
                if still and len(frames) == 46:
                    im.save(still)
                if not frames:
                    palette = im.quantize(colors=254)
                    neutral = (0, 0, 0) if im.getpixel((0, 0))[0] < 128 else (255, 255, 255)
                    palette.putpalette(palette.getpalette()[:762] + list(neutral) + list(neutral))
                frames.append(im.quantize(palette=palette, dither=Image.Dither.NONE))
        frames[0].save(target, save_all=True, append_images=frames[1:],
                       duration=40, loop=0, optimize=False, disposal=1)

def breathing_comparison(before, after, output):
    def timeline(image):
        elapsed = 0
        for i in range(image.n_frames):
            image.seek(i)
            elapsed += image.info.get("duration", 40)
            yield elapsed, image.convert("RGB")

    def sample(animation):
        frames = iter(timeline(animation))
        end, current = next(frames)
        for ms in range(0, 8800, 80):
            while ms >= end:
                end, current = next(frames, (float("inf"), current))
            yield current

    paired, cropped = [], []
    with Image.open(before) as old, Image.open(after) as new:
        # Preserve the 320 × 480 panel pixels in both lanes of the comparison.
        for a, b in zip(sample(old), sample(new)):
            sheet = Image.new("RGB", (640, 508), "#101012")
            sheet.paste(a, (0, 28))
            sheet.paste(b, (320, 28))
            labels = ImageDraw.Draw(sheet)
            labels.text((12, 7), "7aacf96", fill="#eee2ff")
            labels.text((332, 7), "Coordinated breathing", fill="#eee2ff")
            paired.append(sheet.quantize(colors=256))
            close = b.crop((41, 143, 279, 258)).resize((476, 230), Image.Resampling.NEAREST)
            cropped.append(close.quantize(colors=256))
    for frames, name in ((paired, "breathing-before-after"), (cropped, "shoulder-close-up")):
        frames[0].save(output/f"{name}.gif", save_all=True, append_images=frames[1:],
                       duration=80, loop=0, optimize=False, disposal=1)


def subtitles(exe, motion, target):
    # Font metrics come from the desktop font. Positions, text and opacity
    # are emitted by the same caption state machine used on the device.
    try:
        font = ImageFont.truetype("DejaVuSansMono.ttf", 17)
    except OSError:
        font = ImageFont.load_default(size=17)
    advance = round(font.getlength("M"))
    trace = subprocess.check_output([exe, "--track", str(advance)], text=True)
    poses = []
    with Image.open(motion) as gif:
        for n in range(0, gif.n_frames, 2):
            gif.seek(n)
            poses.append(gif.convert("RGB"))
    frames = []
    for row in trace.splitlines():
        ms, x, opacity, ink, answer, line = row.split("\t", 5)
        im = poses[(int(ms)//80) % len(poses)].copy()
        if int(opacity):
            area = im.crop((0,438,320,480))
            strip = Image.new("RGB",area.size,"#101012")
            draw = ImageDraw.Draw(strip)
            fg=(255,255,255) if answer=="1" else (168,199,250)
            color=tuple(bg+round((v-bg)*int(ink)/int(opacity)) for bg,v in zip((16,16,18),fg))
            for i,char in enumerate(line):
                draw.text((int(x)+i*advance,21),char,font=font,anchor="lm",
                          fill=color)
            draw.rectangle((0,0,9,41),fill="#101012")
            draw.rectangle((310,0,319,41),fill="#101012")
            im.paste(Image.blend(area,strip,int(opacity)/255),(0,438))
        frames.append(im.quantize(colors=256))
    frames[0].save(target, save_all=True, append_images=frames[1:], duration=80, loop=0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("executable", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for mode, name in enumerate(("full_body", "half_body")):
        root = Path(__file__).resolve().parents[1] / "character"
        exe = args.executable.resolve()
        generate(exe, root/"aura"/name, args.output/(name+".gif"), mode)
    purple = args.output/"purple-motion"
    purple.mkdir(exist_ok=True)
    for mode, view in enumerate(("full_body","half_body"), start=2):
        for scenario in ("blink","mouth","breathing","hands","hair","dress","idle","speech","disabled"):
            still = purple/f"{view}-black.png" if scenario == "idle" else None
            generate(exe, root/"purple"/"black"/view, purple/f"{view}-{scenario}.gif", mode, scenario, still)
        generate(exe, root/"purple"/"white"/view, purple/f"{view}-white-idle.gif", mode, "idle",
                 purple/f"{view}-white.png")
    before = purple/"half_body-before-breathing.gif"
    generate(exe, root/"purple"/"black"/"half_body", before, 3, "before-breathing")
    breathing_comparison(before, purple/"half_body-breathing.gif", purple)
    for scenario in ("breathing-disabled", "hand-disabled", "fast-breathing", "slow-breathing", "runtime-speed-change"):
        generate(exe, root/"aura"/"half_body", args.output/(scenario+".gif"), 1, scenario)
    subtitles(exe, args.output/"half_body.gif", args.output/"subtitles-black.gif")
    with tempfile.TemporaryDirectory() as tmp:
        white = Path(tmp)/"white.gif"
        generate(exe, root/"half_body", white, 1)
        subtitles(exe, white, args.output/"subtitles-white.gif")

