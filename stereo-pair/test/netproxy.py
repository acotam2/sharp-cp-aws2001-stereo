"""UDP proxy that imitates a home Wi-Fi hop: delay, jitter, spikes and loss, both ways.
usage: netproxy.py LISTEN_PORT TARGET_PORT base_ms jitter_ms loss spike_prob spike_ms"""
import heapq, random, select, socket, sys, time
lp, tp = int(sys.argv[1]), int(sys.argv[2])
base, jit, loss, sp, sm = map(float, sys.argv[3:8])
random.seed(1)
a = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); a.bind(("127.0.0.1", lp))
b = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); b.bind(("127.0.0.1", 0))
client = None; q = []; n = 0; hold = 0
while True:
    now = time.monotonic()
    while q and q[0][0] <= now:
        _, _, s, d, to = heapq.heappop(q); s.sendto(d, to)
    to = max(0, q[0][0] - time.monotonic()) if q else 0.05
    for s in select.select([a, b], [], [], to)[0]:
        d, src = s.recvfrom(4096); now = time.monotonic()
        if s is a: client = src; out = (b, ("127.0.0.1", tp))
        else: out = (a, client)
        if random.random() < loss: continue
        if random.random() < sp: hold = now + sm / 1000   # everything stalls for a while
        n += 1
        t = max(now + base / 1000 + random.expovariate(1 / (jit / 1000)), hold)
        heapq.heappush(q, (t, n, out[0], d, out[1]))
