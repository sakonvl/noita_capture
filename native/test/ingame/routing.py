# routing.py <out dir>: how loud every track is while only one kind of sound plays (routing.lua, DLL built with -DNC_DUMP)
import sys, re, numpy as np
d = sys.argv[1]; rate = 48000; B = 64; n = 6
x = np.memmap(d + "/tracks.f32", np.float32, "r"); nb = len(x) // (n * B * 2); x = x[:nb * n * B * 2].reshape(nb, n, B, 2)
sec = lambda s: int(s[0:2]) * 3600 + int(s[3:5]) * 60 + float(s[6:])
start, ph = None, []
for l in open(d + "/capture_log.txt", errors="replace"):
    m = re.match(r"\[([\d:.]+)\] (.*)", l)
    if not m: continue
    q = re.search(r"tracks from (\d+), video at (\d+)", m[2])
    if q: start = sec(m[1]) - ((int(q[2]) - int(q[1])) % 2**32) / rate        # at 60 fps the video position runs with the clock
    if "lua: phase " in m[2]: ph.append((sec(m[1]) - start, m[2].split("phase ")[1].strip()))
db = lambda v: 10 * np.log10((np.asarray(v, float) ** 2).mean() + 1e-12)
cols = ["Main", "Projectiles", "Enemies", "Environment", "Music", "sum-Main"]
print("%-14s" % "dB" + "".join("%13s" % c for c in cols) + "   correlation of sum and main")
for t, name in ph:
    a, b = int((t + .3) * rate / B), int((t + 5) * rate / B); y = x[a:b]
    if len(y) < 100: print(name, "not recorded"); continue
    m, tr = np.asarray(y[:, 0], float), np.asarray(y[:, 2:6], float); s = tr.sum(1)
    print("%-14s" % name + "%13.1f" % db(m) + "".join("%13.1f" % db(tr[:, i]) for i in range(4)) + "%13.2f" % (db(s) - db(m)) + "%12.4f" % ((s * m).sum() / np.sqrt((s * s).sum() * (m * m).sum() + 1e-30)))
