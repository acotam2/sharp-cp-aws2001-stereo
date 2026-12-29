# ok.wav: two rising notes. fail.wav: three low notes. 48 kHz stereo, quiet.
import math, struct, sys, wave
R = 48000
def make(name, notes):
    s = [0] * (R // 5)
    for f, d in notes:
        n = int(R * d)
        s += [int(5500 * math.sin(2 * math.pi * f * i / R) * min(1, i / 480, (n - i) / 2400)) for i in range(n)]
        s += [0] * (R // 12)
    s += [0] * (R // 4)
    with wave.open(f'{sys.argv[1]}/{name}.wav', 'wb') as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(R)
        w.writeframes(b''.join(struct.pack('<hh', x, x) for x in s))
make('ok', [(523, .22), (784, .4)])
make('fail', [(330, .35), (262, .35), (220, .6)])
