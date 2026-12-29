#!/bin/bash
# Two engines; the sound settings are sent to the leader only. Both sides must follow.
D=$(dirname "$0"); O=/tmp/forward; rm -rf $O; mkdir -p $O; B=${B:-/tmp/stereod.host}
$B leader port=42800 id=stereo out=sim:$O/L.raw:0 bt=sim airplay=none mixer= amp=0 verbose=1 2>$O/L.log & A1=$!
$B follower port=42800 id=stereo out=sim:$O/R.raw:0 peer=127.0.0.1:42800 mixer= amp=0 verbose=1 2>$O/R.log & A2=$!
python3 - <<'P'
import socket, struct, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.settimeout(1)
h = 2166136261
for c in b'stereo': h = ((h ^ c) * 16777619) & 0xffffffff
hdr = lambda t: struct.pack('<IIBBhIIIIqqqH', 0x53505231, h, t, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
def dsp(on, g, bal, swap, lat=150): s.sendto(hdr(6) + struct.pack('<13h', on, *g, bal, swap, lat), ('127.0.0.1', 42800))
time.sleep(6); dsp(1, [0]*9, -100, 0); time.sleep(5); dsp(1, [0]*9, 100, 0); time.sleep(5); dsp(1, [0]*9, 100, 1); time.sleep(5)
s.sendto(hdr(7), ('127.0.0.1', 42800)); r = s.recv(999); print('status: playing', r[9], 'second speaker', struct.unpack('<H', r[-2:])[0])
P
kill $A1 $A2; wait 2>/dev/null
python3 - $O <<'P'
# after a swap the balance follows the channel, because the speaker that plays right now stands on the right
import sys, numpy as np
sys.path.insert(0, '.')
MAG = (0x4b52414d4b52414d).to_bytes(8, 'little'); bad = 0
for f in 'LR':
    b = open(f'{sys.argv[1]}/{f}.raw', 'rb').read(); i = b.find(MAG); x = np.frombuffer(b[i+32:i+32+(len(b)-i-32)//2*2], '<i2').astype(float)
    r = [x[-int(a*48000):-int(z*48000)].std() for a, z in ((18.5, 16), (13.5, 10.5), (8.5, 5.5), (3.5, .6))]
    want = {'L': (1, 1, 0, 1), 'R': (1, 0, 1, 0)}[f]; ok = all((v > 50) == bool(w) for v, w in zip(r, want)); bad |= not ok
    print('ok  ' if ok else 'FAIL', f, 'level: normal, all left, all right, all right swapped:', *(round(v) for v in r))
sys.exit(bad)
P
