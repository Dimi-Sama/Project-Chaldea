"""Independent RGBA oracle for all nine completed semantic frames."""
import argparse
import hashlib
import json
from pathlib import Path

def expected(frame,x,y):
    color=[0.,0.,0.,0.]
    tint=(1,1,1) if frame%3==1 else (.5,1,.5) if frame%3==2 else (1,.5,1)
    if 16<=x<112 and 16<=y<112:
        rgb=((0,0,1),(1,1,1),(1,0,0),(0,1,0))[(y>=64)*2+(x>=64)]
        color=[rgb[i]*tint[i] for i in range(3)]+[1.]
    if 16<=x<48 and 32<=y<96:color=[0.,1.,0.,1.]
    if 64<=x<112 and 16<=y<64:color=[color[0]*.5,color[1]*.5,color[2]*.5+.5,1.]
    if 112<=x<128 and 0<=y<16:color=[.5,0.,0.,.5]
    return tuple(round(value*255) for value in color)

def main():
    p=argparse.ArgumentParser();p.add_argument('gl_prefix');p.add_argument('vk_prefix');p.add_argument('--tolerance',type=int,default=1);args=p.parse_args()
    if not 0<=args.tolerance<=1:p.error('tolerance must be 0 or 1')
    report={'schema':1,'workload':'nine-frame-depth-alpha-cull-pingpong','pixels_per_frame':16384,'channels':'RGBA','tolerance':args.tolerance,'frames':[]}
    passed=True
    for frame in range(1,10):
        captures={label:Path(f'{prefix}-{frame:02}.rgba').read_bytes() for label,prefix in (('gl',args.gl_prefix),('vk',args.vk_prefix))}
        for data in captures.values():assert len(data)==128*128*4,'truncated RGBA capture'
        row={'frame':frame}
        for label,data in captures.items():
            bad=0;maximum=0
            for y in range(128):
                for x in range(128):
                    oracle=expected(frame,x,y);offset=(y*128+x)*4
                    delta=max(abs(data[offset+i]-oracle[i]) for i in range(4));maximum=max(maximum,delta);bad+=delta>args.tolerance
            row[label]={'oracle_mismatch_pixels':bad,'max_channel_error':maximum,'sha256':hashlib.sha256(data).hexdigest()};passed &= bad==0
        gl,vk=captures['gl'],captures['vk'];row['cross_mismatch_pixels']=sum(gl[i:i+4]!=vk[i:i+4] for i in range(0,len(gl),4));passed &= row['cross_mismatch_pixels']==0
        report['frames'].append(row)
    for label,prefix in (('gl',args.gl_prefix),('vk',args.vk_prefix)):
        stats=json.loads(Path(f'{prefix}-stats.json').read_text());report[label+'_stats']=stats
        passed &= stats['status']==0 and stats['frames']==stats['completed']==stats['captures']==9 and stats['slot_reuses']==7 and stats['deferred_deletions']==9
    report['passed']=bool(passed);print(json.dumps(report,indent=2));return 0 if passed else 1

if __name__=='__main__':raise SystemExit(main())
