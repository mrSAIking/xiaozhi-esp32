"""Run from repository root. Compare three AUM1 loops with Chrome RGB565 checks."""
import json
import pathlib
import statistics
import subprocess
import tempfile
from PIL import Image

samples = pathlib.Path('scripts/tests/media')
out = pathlib.Path('previews/media')
out.mkdir(parents=True, exist_ok=True)
report = {}
with tempfile.TemporaryDirectory() as tmp:
    exe = pathlib.Path(tmp)/'decode'
    subprocess.run(['g++','-std=c++17','-O2','-Wall','-Werror','-Imain/boards/anime-companion-s3',
                    'scripts/tests/media_host.cc','-o',str(exe)], check=True)
    for name, checks in json.loads((samples/'checks.json').read_text()).items():
        data = (samples/(name+'.aum')).read_bytes()
        run = subprocess.run([str(exe)],input=data,capture_output=True,check=True)
        rows = [list(map(int,line.split())) for line in run.stderr.splitlines()]
        assert [row[0] for row in rows] == checks*3+checks[:1], name
        assert len(run.stdout)==307200*len(checks)
        frames = [Image.frombytes('RGB',(320,480),run.stdout[i:i+307200],'raw','BGR;16')
                  for i in range(0,len(run.stdout),307200)]
        frames[0].save(out/(name+'.png'))
        # Desktop playback includes an allowance for 10 MHz SPI and conversion.
        delays = [max(d,round(p*0.0024*1.35)) for _,d,p,_ in rows[len(checks):2*len(checks)]]
        frames[0].save(out/(name+'.gif'),save_all=True,append_images=frames[1:],duration=delays,loop=0)
        report[name] = dict(size=len(data),frames=len(checks),key_us=rows[0][3]/1000,
                            mean_delta_us=statistics.mean(r[3] for r in rows[1:])/1000,
                            mean_spi_ms=statistics.mean(r[2] for r in rows[1:])*0.0024)
print(report)
(out/'results.json').write_text(json.dumps(report,indent=2))
