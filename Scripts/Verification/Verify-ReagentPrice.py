"""Measure the copper icon against the actual frame on the 1280x900 First Aid reagent capture."""
import json
from pathlib import Path
import sys
from PIL import Image
from statistics import mean

for folder in sys.argv[1:]:
    with Image.open(Path(folder) / '02-linen-cloth-reagent.png') as shot:
        assert shot.size == (1280,900)
        rgb = shot.convert('RGB')
    border = max(range(113,175),key=lambda x:mean(min(rgb.getpixel((x,y))) for y in range(395,414)))
    assert mean(min(rgb.getpixel((border,y))) for y in range(395,414)) >= 70
    coin = []
    for y in range(409,427):
        for x in range(121,155):
            r,g,b=rgb.getpixel((x,y))
            if r>120 and r>g+18 and g>b+8: coin.append(x)
    assert len(coin)>=24
    gap=border-max(coin)
    print(json.dumps(dict(folder=folder, edge=border, coinRight=max(coin),gap=gap,within=gap>=3)))
    if gap<3:sys.exit(1)
