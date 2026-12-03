"""Author Aura Purple from its original straight-alpha PNG. Coordinates are source pixels."""
import json
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.ndimage import distance_transform_edt, minimum_filter

import prepare_assets as face
from aura_assets import encode

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "purple"
VIEWS = {"full_body": (-378, -24, 1480, 2220), "half_body": (42, -16, 640, 960)}
# Traced inside lash, lower lid, and lash thickness at each source column.
TRACES = [
    [(280,180,180,2),(290,181,185,4),(301,177,191,5),(315,176,194,5),
     (326,177,193,4),(334,181,189,3),(339,185,185,1)],
    [(381,185,185,1),(388,177,191,3),(399,176,193,5),(411,176,194,5),
     (422,179,191,5),(430,181,185,4),(438,177,177,2)],
]
BOXES = {"eyes": (275,162,444,204), "mouth": (331,230,392,271)}


def clean(im):
    rgba = np.array(im)
    rgb, alpha = rgba[:, :, :3], rgba[:, :, 3]
    edge = minimum_filter(alpha, 9) < 220
    core = (alpha >= 240) & ~edge
    near = distance_transform_edt(~core, return_distances=False, return_indices=True)
    # The supplied edge includes isolated saturated blue/magenta remnants.
    # Correct fringe RGB only, retaining each original coverage value.
    ids = edge & (alpha > 0)
    inner = rgb[tuple(near[:, ids])].astype(float)
    observed = rgb[ids].astype(float)
    difference = np.linalg.norm(observed-inner, axis=1)
    fraction = np.clip((difference-30)/65, 0, 1)[:, None]
    rgb[ids] = np.rint(observed*(1-fraction) + inner*fraction)
    return Image.fromarray(rgba)


def expression(master, group, state):
    if state in ("open", "closed") and (group, state) != ("eyes", "closed"):
        return master
    rgb = np.asarray(master.convert("RGB"), dtype=float)
    x0, y0, x1, y1 = BOXES[group]
    y, x = np.mgrid[y0:y1, x0:x1]
    patch = rgb[y0:y1,x0:x1].copy()
    if group == "eyes":
        for side in range(2):
            col, weight = face.eye(rgb, x, y, side, .52 if state=="half" else 1., TRACES)
            patch = face.mix(patch, col, weight)
    else:
        # Register the existing lip shader to the neutral seam at (361,244).
        dx, dy = -113, 30
        local = np.roll(rgb, (-dy,-dx), axis=(0,1))
        col, weight = face.mouth(local, x-dx, y-dy, state)
        patch = face.mix(patch, col, weight)
    result = master.copy()
    edit = Image.fromarray(np.uint8(np.rint(np.clip(patch,0,255)))).convert("RGBA")
    edit.putalpha(master.getchannel("A").crop((x0,y0,x1,y1)))
    result.paste(edit, (x0,y0))
    return result


def project(im, view, bg):
    x,y,w,h = view
    canvas = Image.new("RGB",(w,h),bg)
    canvas.paste(im,(-x,-y),im.getchannel("A"))
    return canvas.resize((320,480), Image.Resampling.LANCZOS)


def build():
    master = clean(Image.open(OUT/"original.png"))
    master.save(OUT/"master.png")
    previews = OUT/"previews"
    previews.mkdir(exist_ok=True)
    for group, states in face.STATES.items():
        box = BOXES[group]
        sheet = Image.new("RGB", ((box[2]-box[0])*len(states),box[3]-box[1]))
        for i,state in enumerate(states):
            sheet.paste(expression(master,group,state).crop(box), (i*(box[2]-box[0]),0))
        sheet.resize((sheet.width*2,sheet.height*2)).save(previews/(group+".png"))
    for bg in ("black","white"):
        for mode,view in VIEWS.items():
            folder = OUT/bg/mode
            spec = json.loads((ROOT/"aura"/mode/"manifest.json").read_text())
            spec.pop("features_xywh")
            spec["master_view_xywh"] = view
            spec["breathing_region_xywh"] = [110,72,100,88] if mode=="full_body" else [45,158,230,185]
            spec["frames"] = {}
            base = project(master,view,bg)
            base.save(previews/(mode+"-"+bg+".png"))
            folder.mkdir(parents=True,exist_ok=True)
            (folder/"base.rgb565").write_bytes(encode(base))
            total = 320*480*2
            for group,states in face.STATES.items():
                (folder/group).mkdir(exist_ok=True)
                frames = spec["frames"][group] = {}
                x,y,w,h=view
                l,t,r,b=BOXES[group]
                box = (int((l-x)*320/w)-2,int((t-y)*480/h)-2,
                       int((r-x)*320/w)+3,int((b-y)*480/h)+3)
                for state in states:
                    patch = project(expression(master,group,state),view,bg).crop(box)
                    filename = f"{group}/{group}_{state}.rgb565"
                    frames[state] = dict(file=filename,x=box[0],y=box[1],width=patch.width,height=patch.height)
                    data = encode(patch)
                    (folder/filename).write_bytes(data)
                    total += len(data)
            spec["production_bytes"] = total
            (folder/"manifest.json").write_text(json.dumps(spec,indent=2)+chr(10))

if __name__ == "__main__":
    build()
