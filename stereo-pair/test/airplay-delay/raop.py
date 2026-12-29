"""Stand-in for an iPhone sending classic AirPlay: real-time pacing, 77175-frame latency request, resends on request, FLUSH.
usage: raop.py port outdir script [loss] [stall_every_s stall_ms] [reorder]
script: comma list of play:SECONDS pause:SECONDS skip:SECONDS (skip = flush and go straight on with new audio)"""
import socket, struct, sys, threading, time, random, heapq, numpy as np
port, out, script = int(sys.argv[1]), sys.argv[2], sys.argv[3]
loss = float(sys.argv[4]) if len(sys.argv) > 4 else 0
stall_every, stall_ms = (float(sys.argv[5]), float(sys.argv[6])) if len(sys.argv) > 6 else (0, 0)
LAT = 77175; N = 352
now = lambda: time.clock_gettime_ns(time.CLOCK_MONOTONIC_RAW)
rnd = random.Random(5)
def udp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(('127.0.0.1', 0)); return s
aud, ctl, tim = udp(), udp(), udp()
def ntp(t): return struct.pack('>II', t // 10**9, (t % 10**9 << 32) // 10**9)
stats = dict(sent=0, lost=0, resend=0)
# the "air": everything goes through one queue that sometimes stalls, like Wi-Fi with interference or power save
q = []; cv = threading.Condition(); base = now(); stalls = []
if stall_every:
    t = 6.0
    while t < 600: stalls.append((t, t + stall_ms / 1000 * rnd.uniform(.5, 1))); t += rnd.uniform(.6, 1.4) * stall_every
def air(sock, data, to):
    t = (now() - base) / 1e9 + 0.002 + rnd.expovariate(1 / 0.002)
    for a, b in stalls:
        if a <= t < b: t = b + rnd.uniform(0, .003)
    with cv: heapq.heappush(q, (t, rnd.random(), sock, data, to)); cv.notify()
def pump():
    while True:
        with cv:
            while not q: cv.wait()
            d = q[0][0] - (now() - base) / 1e9
            if d > 0: cv.wait(d); continue
            _, _, s, data, to = heapq.heappop(q)
        s.sendto(data, to)
threading.Thread(target=pump, daemon=True).start()
def timing():
    while True:
        p, a = tim.recvfrom(200); r = now()
        tim.sendto(b'\x80\xd3\x00\x07\0\0\0\0' + p[24:32] + ntp(r) + ntp(now()), a)
threading.Thread(target=timing, daemon=True).start()
hist = {}
def control():
    while True:
        p, a = ctl.recvfrom(200)
        if p[1] == 0xd5:
            s, n = struct.unpack('>HH', p[4:8])
            for i in range(n):
                k = (s + i) & 0xffff; stats['resend'] += 1
                if k in hist and rnd.random() >= loss: air(ctl, b'\x80\xd6\x00\x01' + hist[k], rc)
threading.Thread(target=control, daemon=True).start()
c = socket.create_connection(('127.0.0.1', port)); f = c.makefile('rb'); cs = 0
def req(m, h={}, body=b''):
    global cs; cs += 1
    r = f'{m} rtsp://127.0.0.1/1 RTSP/1.0\r\nCSeq: {cs}\r\nUser-Agent: AirPlay/860.7.1\r\nClient-Instance: 1\r\nDACP-ID: 1\r\n'
    for k, v in h.items(): r += f'{k}: {v}\r\n'
    c.sendall((r + (f'Content-Length: {len(body)}\r\n' if body else '') + '\r\n').encode() + body)
    st = f.readline().decode(); hd = {}
    while (l := f.readline().decode().strip()): k, v = l.split(':', 1); hd[k] = v.strip()
    if 'Content-Length' in hd: f.read(int(hd['Content-Length']))
    if '200' not in st: print('RTSP', m, st)
    return hd
sdp = 'v=0\r\no=iTunes 1 0 IN IP4 127.0.0.1\r\ns=iTunes\r\nc=IN IP4 127.0.0.1\r\nt=0 0\r\nm=audio 0 RTP/AVP 96\r\na=rtpmap:96 AppleLossless\r\na=fmtp:96 352 0 16 40 10 14 2 255 0 0 44100\r\na=min-latency:11025\r\na=max-latency:88200\r\n'
req('ANNOUNCE', {'Content-Type': 'application/sdp'}, sdp.encode())
h = req('SETUP', {'Transport': f'RTP/AVP/UDP;unicast;interleaved=0-1;mode=record;control_port={ctl.getsockname()[1]};timing_port={tim.getsockname()[1]}'})
T = dict(x.split('=') for x in h['Transport'].split(';') if '=' in x)
ra, rc = ('127.0.0.1', int(T['server_port'])), ('127.0.0.1', int(T['control_port']))
seq, ts = 100, 1000000
req('RECORD', {'Range': 'npt=0-', 'RTP-Info': f'seq={seq};rtptime={ts}'})
time.sleep(1.5) # timing exchange, as when the speaker was picked a moment ago
def alac(pcm):
    n = len(pcm) * 8; v = (((1 << 20) | 1) << n) | int.from_bytes(pcm, 'big'); v = (v << 3) | 7
    bits = 26 + n; pad = -bits % 8
    return (v << pad).to_bytes((bits + pad) // 8, 'big')
ev = []; g = np.random.default_rng(1)
def sync(first): air(ctl, (b'\x90' if first else b'\x80') + b'\xd4\x00\x04' + struct.pack('>I', (ts - LAT) & 0xffffffff) + ntp(now()) + struct.pack('>I', ts), rc)
def play(sec, kind):
    global seq, ts
    x = g.normal(0, 5000, int(sec * 44100 / N) * N); x = np.convolve(x, np.hanning(74)[1:-1] / 6, 'same').clip(-32000, 32000).astype('>i2')
    i = len(ev); x.astype('<i2').tofile(f'{out}/seg{i}.raw')
    st = np.repeat(x, 2).tobytes(); nsync = 0; t0 = now(); ev.append((kind, t0, len(x)))
    for k in range(len(x) // N):
        d = t0 + k * N * 10**9 // 44100 - now()
        if d > 0: time.sleep(d / 1e9)
        if k * N >= nsync: sync(k == 0); nsync += 44100
        p = struct.pack('>BBHII', 0x80, 0xe0 if k == 0 else 0x60, seq, ts, 7) + alac(st[k * N * 4:(k + 1) * N * 4])
        hist[seq] = p; stats['sent'] += 1
        if rnd.random() >= loss: air(aud, p, ra)
        else: stats['lost'] += 1
        seq = (seq + 1) & 0xffff; ts += N
def flush(kind):
    ev.append((kind, now(), 0)); open(f'{out}/seg{len(ev)-1}.raw', 'w')
    time.sleep(.004); req('FLUSH', {'RTP-Info': f'seq={seq};rtptime={ts}'})
for s in script.split(','):
    k, v = s.split(':')
    if k == 'play': play(float(v), 'play')
    elif k == 'pause': flush('pause'); time.sleep(float(v))
    elif k == 'skip': flush('flush'); play(float(v), 'skip')
time.sleep(2.3); req('TEARDOWN')
open(f'{out}/events', 'w').write('\n'.join(f'{a} {b} {n}' for a, b, n in ev))
print('sender:', stats)
