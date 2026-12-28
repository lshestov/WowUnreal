"""Compare the center of the two stock model views to the empty panel on the prior build."""
import argparse
import json
from pathlib import Path
from PIL import Image, ImageChops

def sample(file):
    with Image.open(file) as img:
        if img.size != (1280,900):
            raise ValueError(f'Expected the 1280x900 stock layout for {file.name}')
        return img.convert("RGB").crop((63,241,327,365))

def measure(a,b):
    rgb = ImageChops.difference(a,b)
    delta=ImageChops.lighter(ImageChops.lighter(rgb.getchannel('R'),rgb.getchannel('G')),rgb.getchannel('B'))
    hist=delta.histogram()
    return dict(changed=sum(hist[18:]), strong=sum(hist[40:]), bounds=delta.point(lambda x:255 if x>=18 else 0).getbbox())

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("empty",type=Path,help="Bombay Cat panel with no model, captured before the fix")
    parser.add_argument("captures",type=Path,help="Directory from the companion summon scenario")
    args=parser.parse_args()
    empty=sample(args.empty)
    cat=sample(args.captures/'01-bombay-cat-preview.png')
    horse=sample(args.captures/'05-black-stallion-preview.png')
    report=dict(cat=measure(cat,empty),horse=measure(horse,empty),switch=measure(horse,cat),negative=measure(empty,empty))
    def distinct(v):
        bounds=v['bounds']
        return v['changed']>=250 and bounds is not None and bounds[2]-bounds[0]>=24 and bounds[3]-bounds[1]>=15
    report['passed']=all(distinct(report[n]) for n in ('cat','horse','switch')) and not distinct(report['negative'])
    print(json.dumps(report,indent=2))
    return 0 if report['passed'] else 1

if __name__=="__main__":
    raise SystemExit(main())
