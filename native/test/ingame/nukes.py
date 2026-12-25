# nukes.py <dir> <ffmpeg>: PASS if every explosion of nukes.lua is in the replay, on its tick, to its end, and the video has one frame per tick
# <dir>: an out/ folder of a build with -DNC_DUMP
import re,sys,glob,subprocess,numpy as np
d,ff=sys.argv[1:3]; L=open(d+"/capture_log.txt",errors="replace").read().splitlines(); sorts=[]; slots=[]
want=int([re.search(r"nukes: (\d+) in",l)[1] for l in L if re.search(r"nukes: \d+ in",l)][0])
what=sys.argv[3] if len(sys.argv)>3 else "/explosions/nuke"
for n,l in enumerate(L):
    m=re.search(r"SORT (\w+) \S*?(/\S+) -> (-?\d+)( kept)? at (\d+)",l)
    if m and m[2]==what: sorts.append((n,m[1],int(m[3]),bool(m[4]),int(m[5])))
    m=re.search(r"SLOT (\d+) kind (\d)( kept)?: (\d+) - (\d+), energy (\S+)",l)
    if m: slots.append((n,int(m[1]),bool(m[3]),int(m[4]),int(m[5]),float(m[6])))
def ends(n,s): return next((x for x in slots if x[0]>n and x[1]==s),None)
heard=late=0; worst=0; life=[]; cut=0; last=max(x[4] for x in slots)
starts=[s for s in sorts if not s[3]]
for i,(n,inst,s,_,pos) in enumerate(starts):
    a=ends(n,s); k=next((x for x in sorts if x[3] and x[1]==inst and x[0]>n and not any(y[1]==inst and n<y[0]<x[0] for y in starts)),None); b=ends(k[0],k[2]) if k else None
    if not a or a[5]<1: print("  explosion",i+1,"NOT HEARD"); continue
    heard+=1; off=(a[3]-pos)/48.; worst=max(worst,abs(off)); life.append(((b or a)[4]-a[3])/48000.); late+=abs(off)>70
    if k and not b: cut+=1
    print(f"  {i+1:3d}: tick {pos/800:.2f}, off {off:+.0f} ms, rings {life[-1]:.1f} s{', kept' if k else ''}, energy {a[5]:.0f}+{b[5] if b else 0:.0f}")
fr=[re.search(r"frames (\d+)-(\d+)",l) for l in L]; fr=[f for f in fr if f][0]; frames=int(fr[2])-int(fr[1])+1; fps=30 if any("p30," in l for l in L if "perf:" in l) else 60
f=glob.glob(d+"/clips/*.mp4")[0]
n=subprocess.run([ff,"-loglevel","error","-i",f,"-map","0:v","-c","copy","-f","framecrc","-"],capture_output=True,text=True).stdout.count("\n0,")
x=np.frombuffer(subprocess.run([ff,"-loglevel","error","-i",f,"-map","0:a:0","-f","f32le","-ac","2","-ar","48000","-"],capture_output=True).stdout,np.float32).reshape(-1,2)
e=np.sqrt((x[:len(x)//480*480].reshape(-1,960)**2).mean(1)); e=20*np.log10(e+1e-6)
sp=np.diff([s[4] for s in starts])/800.
print(f"  {len(starts)} of {want} explosions started, {heard} heard, {late} more than 70 ms off their tick (worst {worst:.0f} ms), {cut} cut off, they ring {min(life):.1f}-{max(life):.1f} s, {sp.min() if len(sp) else 0:.0f}-{sp.max() if len(sp) else 0:.0f} ticks apart")
print(f"  replay {frames} frames, video {n} frames = {n/fps:.2f} s, sound {len(x)/48000:.2f} s, peak {abs(x).max():.2f}, loudness of 10 ms pieces: median {np.median(e):.0f} dB")
ok=len(starts)>=want and heard==len(starts) and not late and not cut and min(life)>=2 and n>0 and abs(len(x)/48000-n/fps)<.08
print("  PASS" if ok else "  FAIL"); sys.exit(not ok)
