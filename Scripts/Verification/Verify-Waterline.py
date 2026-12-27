"""Check both sides of the observed flat MH2O surface on the waterline route."""
import argparse
import json
import re
from pathlib import Path
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("log", type=Path, help="Development client.log recorded with -WowTraceLiquidCamera")
parser.add_argument("route", type=Path, nargs="?", default=Path(__file__).parent / "IsolatedInteractions/crystal-lake-camera.json")
args = parser.parse_args()
case = json.loads(args.route.read_text(encoding="utf-8-sig"))
text = args.log.read_text(encoding="utf-8-sig", errors="replace")

def begin(key):
    i=next(k for k,step in enumerate(case['steps']) if step.get('label')==key)
    return text.index(f"GameplayProbe: step {i} ")

pattern=r"LiquidView frame=(\d+) time=([.\d]+) z=([.\d-]+) type=(\d+) wave=(\d) refresh=(\d)"
out={}
for first,last in (("reset-water","submerged"), ("down-water","resurfaced")):
    vs=[(int(f),float(t),float(z),int(c),int(w),int(r)) for f,t,z,c,w,r in re.findall(pattern,text[begin(first):begin(last)])]
    if len(vs) < 4 or {v[3] for v in vs} != {0, 5}:
        raise ValueError(f"{first} is missing one side of the waterline")
    for v in vs:
        if abs(v[2] - 57.631) < .001:
            raise ValueError(f"Too close to the rounded surface height to classify {v}")
        if v[3] != (5 if v[2] < 57.631 else 0) or v[4] != int(v[3] == 5):
            raise ValueError(f"Stale camera liquid type or wave at {v}")
    cross=[(a,b) for a,b in zip(vs,vs[1:]) if a[3]!=b[3]]
    if len(cross) != 1 or cross[0][1][0] != cross[0][0][0] + 1:
        raise ValueError(f"Expected a single crossing on consecutive frames, got {cross}")
    out[first]=dict(frames=len(vs),change=cross[0])
if all(v['change'][1][5] for v in out.values()):
    raise ValueError("Repeat to cover an update outside a 10 Hz lighting tick.")
print(json.dumps(out,indent=2))
