"""look.py dir : for each press, how long until it is heard; and how much of the audio was wrong"""
import sys, numpy as np
d = sys.argv[1]; MAG = (0x4b52414d4b52414d).to_bytes(8, 'little')
def load(f):
    b = open(f, 'rb').read(); i = b.find(MAG); segs = []
    while i >= 0:
        j = b.find(MAG, i + 32); e = j if j >= 0 else len(b); _, t0, ppm, _ = np.frombuffer(b[i:i+32], '<i8')
        segs.append((t0, 48000 * (1 + ppm / 1e9), np.frombuffer(b[i+32:i+32+(e-i-32)//2*2], '<i2').astype(float))); i = j
    return segs
def cut(segs, t, n): # n samples at 44.1 kHz from time t
    o = np.zeros(n); tt = t + np.arange(n) / 44100 * 1e9
    for t0, r, x in segs:
        k = (tt - t0) * 1e-9 * r; m = (k >= 0) & (k < len(x) - 1)
        if m.any(): o[m] = np.interp(k[m], np.arange(len(x)), x)
    return o
ev = [(a, int(b), int(n)) for a, b, n in (l.split() for l in open(d + '/events'))]
S = {s: load(f'{d}/{s}.raw') for s in 'LR'}
for i, (k, t, n) in enumerate(ev):
    line = f'{k:6}'
    for s in 'LR':
        if n == 0:
            y = abs(cut(S[s], t, 44100 * 5 // 2)); w = y[:len(y)//441*441].reshape(-1, 441).max(1); q = np.nonzero(w < 40)[0]
            line += f'  {s}: silent after {q[0]*10 if len(q) else -1:4d} ms'
        else:
            x = np.fromfile(f'{d}/seg{i}.raw', '<i2').astype(float); W = 22050
            y = cut(S[s], t, 44100 * 6); a = min(len(x) - W, 44100) # one second in
            F = np.fft.irfft(np.fft.rfft(y, 1 << 19) * np.conj(np.fft.rfft(x[a:a+W], 1 << 19))); D = int(F[a:len(y)].argmax()) / 44100 * 1e3
            end = (ev[i+1][1] if i + 1 < len(ev) else 1 << 62); L = min(len(x), int((end - t - D * 1e6) * 1e-9 * 44100)) - 1500
            R = 1323; z = cut(S[s], t + D * 1e6 - R / 44100 * 1e9, L + 2 * R + 900); W2 = 882; c = []; dl = []   # 20 ms windows, delay followed within +-30 ms
            for p in range(0, L - W2, W2):
                X = x[p:p+W2]; Z = z[p:p+W2+2*R]; f = np.fft.irfft(np.fft.rfft(Z, 8192) * np.conj(np.fft.rfft(X, 8192)))[:2*R]
                e = np.cumsum(np.r_[0, Z*Z]); e = e[W2:W2+2*R] - e[:2*R]; q = f / (np.sqrt(e * (X @ X)) + 1); b = int(q.argmax()); c.append(q[b]); dl.append(D + (b - R) / 44.1)
            c = np.array(c); dl = np.array(dl); good = c > .8; first = int(np.argmax(good)); bad = int((~good[first:]).sum()); g = dl[good]
            line += f'  {s}: delay {np.median(dl[good]):6.1f} ms (first {g[:5].mean():.1f}, min {g.min():.1f}, max {g.max():.1f}) lost at start {first*20}, later {bad*20} of {len(c)*20} ms'
    print(line)
