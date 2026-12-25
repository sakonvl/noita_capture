# drops.py <dir> <run> [<run> ...]: loudness, quiet moments (p10) and unevenness (std) of the main sound per phase; cut sounds lower p10 and raise std
import re,sys,numpy as np
r=48000; sec=lambda s:int(s[0:2])*3600+int(s[3:5])*60+float(s[6:])
for tag in sys.argv[2:]:
    d=sys.argv[1]+"/"+tag; m=np.fromfile(d+"/main.f32",np.float32).reshape(-1,2).astype(float); st=0; ph=[]
    for l in open(d+"/capture_log.txt",errors="replace"):
        q=re.match(r"\[([\d:.]+)\] (.*)",l)
        if q and "audio: dump starts" in q[2]: st=sec(q[1])
        if q and "lua: phase " in q[2]: ph.append((sec(q[1])-st,q[2].split("phase ")[1].strip()))
    out=[]
    for t,n in ph:
        y=m[int((t+.3)*r):int((t+4)*r)]; w=480; e=10*np.log10((y[:len(y)//w*w].reshape(-1,w*2)**2).mean(1)+1e-10); step=abs(np.diff(y[:,0])); 
        out.append("%s %.1f dB, p10 %.0f, std %.1f"%(n,10*np.log10((y**2).mean()+1e-12),np.percentile(e,10),e.std()))
    print(tag,"|"," | ".join(out))
