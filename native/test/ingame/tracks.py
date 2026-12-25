# tracks.py <out dir>: levels and sync of the separate tracks. Needs numpy, and out/tracks.f32 from a DLL built with -DNC_DUMP.
import sys, glob, subprocess, numpy as np
d = sys.argv[1]; rate = 48000; B = 64
names = ["main", "sum", "Projectiles", "Enemies", "Environment", "Music"]
db = lambda v: 20 * np.log10(np.sqrt((np.asarray(v, float) ** 2).mean()) + 1e-12)
x = np.fromfile(d + "/tracks.f32", np.float32); n = len(names); nb = len(x) // (n * B * 2)
x = x[:nb * n * B * 2].reshape(nb, n, B, 2).transpose(1, 0, 2, 3).reshape(n, -1, 2)
main, tr = x[0], x[-4:]; s = tr.sum(0)
print("%.1f s;" % (nb * B / rate), "  ".join("%s %.1f dB" % (k, db(v)) for k, v in zip(names, x)))
def compare(a, b, what):
    g = (a * b).sum() / (b * b).sum()
    # lag by cross-correlation, both ways up to 100 ms
    m = min(len(a), 1 << 20); fa, fb = np.fft.rfft(a[:m].mean(1), 2 * m), np.fft.rfft(b[:m].mean(1), 2 * m)
    c = np.fft.irfft(fa * np.conj(fb)); w = 4800; c = np.concatenate([c[-w:], c[:w + 1]]); lag = int(np.argmax(c)) - w
    print("%s: level %+.2f dB, fitted gain %.3f, correlation %.4f, difference %.1f dB below, lag %d samples" % (what, db(b) - db(a), g, (a * b).sum() / np.sqrt((a * a).sum() * (b * b).sum()), db(a) - db(a - b), lag))
compare(main, s, "sum of the tracks against the main mix")
sec = [(db(main[i:i + rate]), db(s[i:i + rate])) for i in range(0, len(main) - rate, rate)]
print("per second main/sum dB:", " ".join("%.0f/%.0f" % v for v in sec))
f = np.fft.rfftfreq(4096, 1 / rate); H = np.hanning(4096)
def spec(v): v = v.mean(1); return sum(abs(np.fft.rfft(v[i:i + 4096] * H)) ** 2 for i in range(0, len(v) - 4096, 4096))
a, b = spec(main), spec(s)
print("by frequency (sum - main, dB):", " ".join("%d-%d Hz %+.1f" % (l, h, 10 * np.log10(b[(f >= l) & (f < h)].sum() / a[(f >= l) & (f < h)].sum())) for l, h in ((40, 150), (150, 500), (500, 1500), (1500, 4000), (4000, 10000))))
