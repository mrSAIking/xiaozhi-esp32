"""Review firmware rows at a simulated 390 ms scan and at dense study intervals."""
from pathlib import Path
from PIL import Image
import sys
import tempfile
import subprocess

target=Path(sys.argv[2])
target.mkdir(parents=True,exist_ok=True)
with tempfile.TemporaryDirectory() as tmp:
    subprocess.run([sys.argv[1],tmp],check=True)
    for name in ("crossfade","aura-in","aura-out","auron-in","auron-out"):
        for style,n,delay in (("study",16,60),("budget",2,390)):
            key=f"{style}-{name}"
            frames=[]
            for i in range(n+1):
                with Image.open(Path(tmp)/f"{key}-{i}.ppm") as frame:
                    assert frame.size==(320,480)
                    frames.append(frame.copy())
            assert frames[0].tobytes()!=frames[n].tobytes()
            assert frames[n//2].tobytes() not in (frames[0].tobytes(),frames[n].tobytes())
            if style=="budget":
                frames[1].save(target/(name+"-mid.png"))
            frames[0].save(target/(key+".webp"),save_all=True,append_images=frames[1:],
                           duration=[800]+[delay]*(n-1)+[900],lossless=True,loop=0)
