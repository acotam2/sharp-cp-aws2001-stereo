"""Left/right timing error from two sim outputs. usage: measure.py left.raw right.raw [skip_seconds]"""
import sys, numpy as np
MAG = (0x4b52414d4b52414d).to_bytes(8, "little")
def load(f):
    b = open(f, "rb").read(); segs = []; i = b.find(MAG)
    while i >= 0:
        j = b.find(MAG, i + 32); e = j if j >= 0 else len(b)
        _, t0, ppm, _ = np.frombuffer(b[i:i+32], "<i8")
        x = np.frombuffer(b[i+32:i+32+(e-i-32)//2*2], "<i2").astype(float)
        segs.append((t0, 48000 * (1 + ppm / 1e9), x)); i = j
    return max(segs, key=lambda s: len(s[2]))
L, R = load(sys.argv[1]), load(sys.argv[2]); skip = float(sys.argv[3]) if len(sys.argv) > 3 else 3
start = max(L[0], R[0]) + skip * 1e9
end = min(s[0] + len(s[2]) / s[1] * 1e9 for s in (L, R)) - 0.3e9
W, M, errs, corr = 24000, 1440, [], []
t = start
def cut(s, t, n):
    k = (t + np.arange(n) / 48000 * 1e9 - s[0]) * 1e-9 * s[1]; return np.interp(k, np.arange(len(s[2])), s[2])
while t + (W + M) / 48000 * 1e9 < end:
    a = cut(L, t, W); b = cut(R, t, W)
    if a.std() > 50 and b.std() > 50:
        F = np.fft.irfft(np.conj(np.fft.rfft(a, 2 * W)) * np.fft.rfft(b, 2 * W)); F = np.concatenate([F[-M:], F[:M+1]])
        k = int(F.argmax()); k = min(max(k, 1), 2 * M - 1); y = F[k-1:k+2]
        d = k - M + (y[0] - y[2]) / (2 * (y[0] - 2 * y[1] + y[2])); errs.append(d / 48.0); corr.append(F[k] / (len(a) * a.std() * b.std()))
    t += W / 48000 * 1e9
e, c = np.array(errs), np.array(corr)
print(f"{len(e)} windows  R-L delay ms: mean {e.mean():+.3f}  std {e.std():.3f}  p95|x| {np.percentile(abs(e),95):.3f}  max {abs(e).max():.3f}  | correlation min {c.min():.3f} median {np.median(c):.3f}")
print(" ".join(f"{x:+.3f}" for x in e[:: max(1, len(e) // 24)]))
