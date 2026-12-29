#!/usr/bin/env python3
"""Two simulated speakers, a router and a phone in network namespaces (needs root, iproute2, dnsmasq, busybox).
Runs the real speakerd and net.sh against stand-ins for the Wi-Fi tools:  sim.py [scenario ...]"""
import hashlib, json, os, shutil, struct, subprocess, sys, time, http.client, urllib.parse
HERE = os.path.dirname(os.path.abspath(__file__)); TOP = os.path.dirname(os.path.dirname(HERE))
X = f'x{os.getpid()}'; W = '/tmp/world-' + X; BIN = os.environ.get('SPEAKERD', '/tmp/speakerd.host'); ENG = os.environ.get('STEREOD', '/tmp/stereod.host')
run = lambda *a, **k: subprocess.run(a, capture_output=True, text=True, **k)
key = lambda ssid, pw: hashlib.pbkdf2_hmac('sha1', pw.encode(), ssid.encode(), 4096, 32).hex()
T0 = time.time()
def log(*a): print(f'{time.time()-T0:6.1f}', *a, flush=True)

def clean():
    for n in ('spA', 'spB', 'air', 'phone'):
        for p in run('ip', 'netns', 'pids', X + n).stdout.split(): run('kill', '-9', p)
        run('ip', 'netns', 'del', X + n)
    shutil.rmtree(W, ignore_errors=True); os.makedirs(W); shutil.copy(shutil.which('sleep'), W + '/wpa_supplicant')
def setup():
    clean()
    for n in ('air', 'spA', 'spB', 'phone'): run('ip', 'netns', 'add', X + n); run('ip', '-n', X + n, 'link', 'set', 'lo', 'up')
    for b in ('br-home', 'br-own'): run('ip', '-n', X + 'air', 'link', 'add', b, 'type', 'bridge'); run('ip', '-n', X + 'air', 'link', 'set', b, 'up')
    run('ip', '-n', X + 'air', 'addr', 'add', '192.168.1.1/24', 'dev', 'br-home')
    for s in 'AB':
        for i, p in (('wlan0', 'w'), ('ap0', 'a')):
            run('ip', 'link', 'add', p + s, 'netns', X + 'air', 'type', 'veth', 'peer', 'name', i, 'netns', X + 'sp' + s); run('ip', '-n', X + 'air', 'link', 'set', p + s, 'up')
        run('ip', '-n', X + 'sp' + s, 'link', 'set', 'wlan0', 'address', '02:11:22:33:44:0' + ('1' if s == 'A' else '2'), 'up')
        os.makedirs(f'{W}/{s}/conf'); os.mkfifo(f'{W}/{s}/button')
        shutil.copytree(TOP + '/speaker', f'{W}/{s}/prog')
        shutil.copy(BIN, f'{W}/{s}/prog/speakerd'); shutil.copy(ENG, f'{W}/{s}/prog/stereod')
        for g in (34, 39, 44): os.makedirs(f'{W}/{s}/gpio/gpio{g}'); open(f'{W}/{s}/gpio/gpio{g}/value', 'w').write('0')
        open(f'{W}/{s}/a2dp', 'w').write('IDLE\n'); open(f'{W}/{s}/amp', 'w').write('MUTE\n'); open(f'{W}/{s}/conf/led.map', 'w').write(''.join(f'{c} {W}/{s}/gpio/gpio{g}/value 1 0\n' for c, g in zip('RGB', (34, 39, 44))))
    run('ip', 'link', 'add', 'pp', 'netns', X + 'air', 'type', 'veth', 'peer', 'name', 'eth0', 'netns', X + 'phone'); run('ip', '-n', X + 'air', 'link', 'set', 'pp', 'up'); run('ip', '-n', X + 'phone', 'link', 'set', 'eth0', 'up')
    subprocess.Popen(['ip', 'netns', 'exec', X + 'air', 'dnsmasq', '--conf-file=/dev/null', '-k', '--port=0', '--interface=br-home', '--bind-interfaces', '--dhcp-range=192.168.1.20,192.168.1.90,1h', '--dhcp-leasefile=' + W + '/leases', '--dhcp-authoritative', '--no-ping', '--user=root'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
def router(ssid=None, pw=None, **k):
    if ssid is None:
        if os.path.exists(W + '/home'): os.remove(W + '/home')
        for s in 'AB': run('ip', '-n', X + 'air', 'link', 'set', 'w' + s, 'nomaster') if on(s) == 'home' else 0; 
        for s in 'AB':
            if on(s) == 'home': run('ip', '-n', X + 'sp' + s, 'addr', 'flush', 'dev', 'wlan0')
    else: json.dump({'ssid': ssid, 'key': key(ssid, pw), **k}, open(W + '/home', 'w'))
def on(s):
    try: j = json.load(open(f'{W}/wpa.{s}'))
    except Exception: return None
    if not j['on']: return None
    n = bytes.fromhex(j['nets'][j['sel']]['ssid']).decode()
    return 'own' if n.startswith('Sharp') else 'home'
def power(s, role=None, **env):
    e = dict(os.environ, PATH=HERE + '/bin:' + os.environ['PATH'], WORLD=W, NS=X, SP=s, RUN=f'{W}/{s}/run', CONFIG_DIR=f'{W}/{s}/conf', HOME_WAIT='14', JOIN_WAIT='9', LINK_WAIT='5', LOST_WAIT='5', SEEN_WAIT='5', BT_FIFO=f'{W}/{s}/btfifo',
             RETRY_MINUTE_MS='9000', MISSING_WAIT='5', AUTO_STEP_MS='4000', TWIN_WAIT='4', SCAN_WAIT='1', KEY_WAIT='5', GENTLE_PAUSE='50000', NO_AIRPLAY='1', BUTTON_DEVICE=f'{W}/{s}/button', LED_TEST='1', KEEP_TELNET='1', STATE=f'{W}/{s}/a2dp', AMP=f'{W}/{s}/amp', GPIO=f'{W}/{s}/gpio')
    e.update(env)
    if role: e['ROLE_DEFAULT'] = role
    subprocess.Popen(['ip', 'netns', 'exec', X + 'sp' + s, 'ui_manager.bin'], env=e, start_new_session=True)
    subprocess.Popen(['ip', 'netns', 'exec', X + 'sp' + s, W + '/wpa_supplicant', '99999'], env=e, start_new_session=True)
    # as in start.sh: speakerd is started again whenever it ends
    subprocess.Popen(['ip', 'netns', 'exec', X + 'sp' + s, 'sh', '-c', f'cd {W}/{s}/prog; mkdir -p $RUN; while :; do ./speakerd >> {W}/{s}/log 2>&1; sleep 0.5; done'], env=e, start_new_session=True)
def cut(s):
    for _ in range(2):
        for p in run('ip', 'netns', 'pids', X + 'sp' + s).stdout.split(): run('kill', '-9', p)
    for f in (f'{W}/own.{s}', f'{W}/wpa.{s}', f'{W}/sta.{s}'):
        if os.path.exists(f): os.remove(f)
    for l in 'wa': run('ip', '-n', X + 'air', 'link', 'set', l + s, 'nomaster')
    for i in ('wlan0', 'ap0'): run('ip', '-n', X + 'sp' + s, 'addr', 'flush', 'dev', i)
    shutil.rmtree(f'{W}/{s}/run', ignore_errors=True)
phone_at = [None]
def phone(where):
    if phone_at[0] == where: return
    phone_at[0] = where
    run('ip', '-n', X + 'air', 'link', 'set', 'pp', 'master', 'br-' + where); run('ip', '-n', X + 'phone', 'addr', 'flush', 'dev', 'eth0')
    run('ip', '-n', X + 'phone', 'addr', 'add', '192.168.1.200/24' if where == 'home' else '192.168.77.40/24', 'dev', 'eth0')
def http_(ip, path, body=None, method=None, headers=None, raw=False):
    a = ['ip', 'netns', 'exec', X + 'phone', 'curl', '-s', '--noproxy', ip, '-m', '4', '-w', '\n%{http_code}', '-X', method or ('POST' if body is not None else 'GET')]
    for k, v in (headers or ({'Content-Type': 'application/json'} if body is not None else {})).items(): a += ['-H', f'{k}: {v}']
    if body is not None: a += ['--data-binary', body if isinstance(body, str) else json.dumps(body)]
    r = run(*a, f'http://{ip}{path}'); t, _, c = r.stdout.rpartition('\n')
    try: return int(c), (t if raw else json.loads(t))
    except ValueError: return int(c or 0), t
def ip_of(s, i): 
    for l in run('ip', '-n', X + 'sp' + s, '-4', 'addr', 'show', i).stdout.split('\n'):
        if 'inet ' in l: return l.split()[1].split('/')[0]
def state(s='A'):
    """The state as a phone sees it, wherever this speaker is."""
    if os.path.exists(f'{W}/own.{s}'): phone('own'); ip = ip_of(s, 'ap0')
    elif on(s): phone(on(s)); ip = ip_of(s, 'wlan0')
    else: return None
    if not ip: return None
    c, j = http_(ip, '/api/v1/state'); return dict(j, _ip=ip) if c == 200 else None
def wait(what, f, limit=60):
    t = time.time(); s = None
    while time.time() - t < limit:
        s = state()
        try:
            if s and f(s): log(f'ok   {what} ({time.time()-t:.0f} s)'); return s
        except (KeyError, TypeError): pass
        time.sleep(.5)
    log('FAIL', what, json.dumps(s)); fails.append(what); return s or {}
def check(what, ok, *more): log('ok  ' if ok else 'FAIL', what, *(() if ok else more)); ok or fails.append(what)
def do(path, body, method=None): s = state(); return http_(s['_ip'], '/api/v1/' + path, body, method)
def button(s, secs):
    ev = lambda v: struct.pack('qqHHi', 0, 0, 1, 0x100, v) + struct.pack('qqHHi', 0, 0, 0, 0, 0)
    with open(f'{W}/{s}/button', 'wb', buffering=0) as f: f.write(ev(1)); time.sleep(secs); f.write(ev(0))
pins = lambda s: ''.join(open(f'{W}/{s}/gpio/gpio{g}/value').read().strip() for g in (34, 39, 44)) # red, green, blue
led = lambda s: open(f'{W}/{s}/run/led.now').read()
both = lambda s: s['other_speaker']['online'] and s['other_speaker']['in_sync']
conf = lambda s: open(f'{W}/{s}/conf/settings').read()
fails = []

def pair(home=True):
    setup(); router('Dom ąę', 'haslo-domowe')
    power('A', 'leader'); power('B', 'follower')
    s = wait('first start: own network, both speakers', lambda s: s['network']['state'] == 'standalone' and both(s))
    if home:
        check('join home accepted', do('wifi', {'ssid': 'Dom ąę', 'password': 'haslo-domowe'})[0] == 202)
        wait('both on home Wi-Fi', lambda s: s['network']['state'] == 'home' and both(s))

def first():
    pair(False)
    check('LED blue', led('A') == 'standalone' and led('B') == 'standalone', led('A'), led('B'))
    s = wait('sound prepared by the real audio.sh', lambda s: 'led-unknown' not in s['problems'] and 'sound-not-working' not in s['problems']); time.sleep(3); check('light learned and blue', pins('A') == pins('B') == '001', pins('A'), pins('B'), open(W + '/A/run/audio.log').read())
    c, j = do('mode', {'mode': 'local'}); check('local refused without home', c == 409 and j['error'] == 'no-home-wifi', c, j)
    button('A', .2); time.sleep(.3); check('LED nohome', led('A') == 'nohome', led('A'))
    do('networks/scan', {}); time.sleep(4); c, j = http_(state()['_ip'], '/api/v1/networks'); check('scan lists home', any(n['ssid'] == 'Dom ąę' and n['secure'] for n in j['networks']), j)
    check('wrong password accepted for a try', do('wifi', {'ssid': 'Dom ąę', 'password': 'zle-haslo-1'})[0] == 202)
    s = wait('wrong password: back on own network with the reason', lambda s: s['wifi_job']['state'] == 'failed' and s['network']['state'] == 'standalone' and both(s))
    check('reason', s['wifi_job'].get('error') == 'wrong-password', s.get('wifi_job')); check('nothing saved', not s['home']['configured'] and s['mode'] == 'standalone')
    do('wifi', {'ssid': 'Nie ma', 'password': 'zle-haslo-1'})
    s = wait('missing network: back on own network', lambda s: s['wifi_job']['state'] == 'failed' and s['network']['state'] == 'standalone' and both(s)); check('reason', s['wifi_job'].get('error') == 'not-found', s.get('wifi_job'))
    do('wifi', {'ssid': 'Dom ąę', 'password': 'haslo-domowe'}); wait('right password: both home', lambda s: s['network']['state'] == 'home' and both(s) and s['mode'] == 'local')
    time.sleep(1); check('LED green', led('A') == 'local' and led('B') == 'local' and pins('A') == pins('B') == '010', led('A'), led('B'), pins('A'))
    time.sleep(3); check('no typed password on disk', 'haslo' not in conf('A') + conf('B') + open(W + '/A/log').read())
def modes():
    pair()
    button('B', .2); wait("second speaker's button: both standalone", lambda s: s['network']['state'] == 'standalone' and both(s))
    button('A', .2); wait('first speaker\'s button: both home', lambda s: s['network']['state'] == 'home' and both(s))
    do('mode', {'mode': 'standalone'}); wait('page: both standalone', lambda s: s['network']['state'] == 'standalone' and both(s))
    c, j = do('standalone', {'ssid': 'Sharp Salon', 'password': 'nowe-haslo-9'}); check('new own network accepted', c == 202, j)
    wait('both on the renamed own network', lambda s: s['network']['state'] == 'standalone' and both(s) and s['standalone'] == {'ssid': 'Sharp Salon', 'default_password': False})
    check('same settings on both', conf('A') == conf('B'))
    do('sound', {'gains_db': [3, 0, 0, 0, 0, 0, 0, 0, -2.5], 'balance': -20, 'swap': True, 'name': 'Salon ż'}); time.sleep(8)
    s = wait('sound settings in sync', both); check('sound kept', s['sound']['balance'] == -20 and s['sound']['gains_db'][8] == -2.5 and conf('A') == conf('B'), s)
    button('B', 10.5); s = wait('10 s hold: reset to the first network', lambda s: s['standalone']['default_password'] and s['network']['state'] == 'standalone' and both(s) and not s['home']['configured'], 60)
    check('reset keeps the sound', s['sound']['balance'] == -20)
class player:
    """Stands in for a2dp_player.bin: one command per open of its pipe, with the effects found in the real program."""
    def __init__(p, s, answers=True):
        import threading
        p.s, p.got, p.sees, p.answers = s, [], 'known', answers; os.mkfifo(f'{W}/{s}/btfifo'); threading.Thread(target=p.listen, daemon=True).start()
    def phone(p, on=True): open(f'{W}/{p.s}/a2dp', 'w').write('CONNECTED\n' if on else 'IDLE\n'); p.sees = 'nobody' if on else p.sees
    def listen(p):
        while True:
            with open(f'{W}/{p.s}/btfifo') as f: c = f.read(31).strip()
            p.got.append(c)
            if c in ('PAIRING', 'STOPCONNECT') and p.answers: p.phone(False)
            if c == 'PAIRING' and p.answers: open(f'{W}/{p.s}/a2dp', 'w').write('PAIRING\n')
            p.sees = {'PAIRING': 'everybody', 'STOPPAIR': 'nobody', 'STOPCONNECT': 'nobody', 'STARTCONNECT': 'known'}[c]; time.sleep(.3)
def until(what, f, limit):
    t = time.time()
    while time.time() - t < limit and not f(): time.sleep(.2)
    check(what, f())
def hold():
    pair(); a, b = player('A', False), player('B'); until('second speaker hides', lambda: b.sees == 'nobody', 5); b.got.clear()
    a.phone(); button('B', 3); time.sleep(1.5); check('hold: the first player lets the phone go, the second stays hidden', a.got == ['PAIRING'] and not b.got and b.sees == 'nobody', a.got, b.got); check('LED pairing', led('A') == 'pairing', led('A'))
    s = wait('a phone that stays is reported', lambda s: 'phone-still-connected' in s['problems'], 15); open(W + '/A/a2dp', 'w').write('IDLE\n')
    s = wait('network untouched, message gone', lambda s: s['network']['state'] == 'home' and both(s) and 'phone-still-connected' not in s['problems'], 5)
    for s in 'AB':
        for p in run('ip', 'netns', 'pids', X + 'sp' + s).stdout.split():
            if open(f'/proc/{p}/comm').read().strip() == 'wpa_supplicant': run('kill', '-9', p)
        run('ip', '-n', X + 'air', 'link', 'set', 'w' + s, 'nomaster'); run('ip', '-n', X + 'sp' + s, 'addr', 'flush', 'dev', 'wlan0')
    wait('Wi-Fi program killed on both: both home again', lambda s: s['network']['state'] == 'home' and both(s), 60)
def hidden():
    setup(); router('Dom ąę', 'haslo-domowe'); a, b = player('A'), player('B'); b.phone() # connected on its own before our software started
    power('A', 'leader', SHOW_WAIT='6'); power('B', 'follower', SHOW_WAIT='6'); wait('both speakers', both)
    until('the phone is sent away from the second speaker, which hides', lambda: b.got[:1] == ['STOPCONNECT'] and b.sees == 'nobody', 25); check('the first speaker is left alone', not a.got and a.sees == 'known', a.got)
    b.got.clear(); b.phone(); until('a phone that gets through is sent away', lambda: 'STOPCONNECT' in b.got and b.sees == 'nobody', 9); b.got.clear()
    do('mode', {'mode': 'standalone'}); time.sleep(5); wait('together again', both)
    do('bluetooth/release', {}); until('page: the first speaker looks for a phone', lambda: a.got == ['PAIRING'], 5); check('the second stays hidden', b.sees == 'nobody', b.got)
    time.sleep(7); check('purple while phones can find it', led('A') == 'pairing', led('A')); a.phone(); time.sleep(2); check('no longer once a phone is there', led('A') != 'pairing', led('A'))
    b.got.clear(); run('sh', '-c', f'kill -9 $(ip netns pids {X}spB | xargs -I% sh -c "readlink /proc/%/exe | grep -q speakerd && echo %")'); time.sleep(3); wait('second program killed: back', both); check('and still hidden', b.sees == 'nobody', b.got)
    b.got.clear(); cut('A'); until('first speaker gone: the second can be reached', lambda: b.sees == 'known', 25); button('B', 3); until('and pairs with its button', lambda: b.sees == 'everybody', 5)
    power('A', SHOW_WAIT='6'); until('first speaker back: hidden again', lambda: b.sees == 'nobody', 60); check('marker for stop.sh', os.path.exists(W + '/B/run/bt-hidden'))
    b.got.clear(); e = dict(os.environ, PATH='/usr/bin:/bin', RUN=f'{W}/B/run', BT_FIFO=f'{W}/B/btfifo'); open(W + '/B/run/x', 'w')
    run('sh', '-c', f'for p in $(ip netns pids {X}spB); do case "$(readlink /proc/$p/exe)" in *speakerd) kill -TERM $p;; */dash|*/sh|*/bash) kill -9 $p;; esac; done'); until('software stopped: normal speaker', lambda: b.got == ['STARTCONNECT'] and b.sees == 'known', 8); check('marker gone', not os.path.exists(W + '/B/run/bt-hidden'))
    open(W + '/B/run/bt-hidden', 'w'); r = subprocess.run([f'{W}/B/prog/speakerd', 'bluetooth-on'], env=e); until('stop.sh after a crash: normal speaker', lambda: b.got[-1] == 'STARTCONNECT' and len(b.got) == 2 and r.returncode == 0, 3)
def router_():
    pair()
    t = time.time(); router(); time.sleep(1)
    s = wait('router off: own network as a stopgap', lambda s: s['network']['state'] == 'fallback', 60); time.sleep(1); check('LED fallback', led('A') == 'fallback', led('A'))
    wait('second speaker follows', both, 60)
    router('Dom ąę', 'haslo-domowe'); wait('router back: both home again', lambda s: s['network']['state'] == 'home' and both(s), 200)
    router(); router('Dom ąę', 'inne-haslo-77'); [run('ip', '-n', X + 'sp' + x, 'addr', 'flush', 'dev', 'wlan0') for x in 'AB']
    s = wait('password changed at the router: stopgap', lambda s: s['network']['state'] == 'fallback', 80); check('reason', s['home'].get('last_error') == 'wrong-password', s.get('home'))
    wait('second speaker comes to the stopgap', both, 90); do('wifi', {'ssid': 'Dom ąę', 'password': 'inne-haslo-77'}); wait('new password from the stopgap page: both home', lambda s: s['network']['state'] == 'home' and both(s), 90)
    do('wifi', {'ssid': 'Dom ąę', 'password': 'pomylka-123'}); s = wait('wrong password while at home: returns to the old network', lambda s: s['wifi_job']['state'] == 'failed' and s['network']['state'] == 'home' and both(s), 90)
def cuts():
    pair()
    cut('B'); s = wait('second speaker off is noticed', lambda s: 'second-speaker-missing' in s['problems']); check('LED alone', led('A') == 'local-alone', led('A'))
    do('sound', {'balance': 35}); router('Nowa', 'nowe-haslo-1'); c, j = do('wifi', {'ssid': 'Nowa', 'password': 'nowe-haslo-1'}); check('asks before leaving the second speaker behind', c == 409 and j['error'] == 'second-speaker-offline', j); do('wifi', {'ssid': 'Nowa', 'password': 'nowe-haslo-1', 'even_if_other_speaker_is_off': True})
    wait('first speaker on the new router', lambda s: s['network']['state'] == 'home' and s['home']['ssid'] == 'Nowa')
    power('B'); time.sleep(12); do('mode', {'mode': 'standalone'}); s = wait('second speaker, off during the change, comes back in standalone', both, 90)
    do('mode', {'mode': 'local'}); s = wait('and follows to the new router', lambda s: s['network']['state'] == 'home' and both(s), 90); check('and has the settings', conf('A') == conf('B'))
def damage():
    pair()
    # power cut of both while a wrong network is being tried
    do('wifi', {'ssid': 'Dom ąę', 'password': 'zle-zle-zle'}); time.sleep(3); cut('A'); cut('B'); power('A'); power('B')
    wait('power cut during a change: both home on the old settings', lambda s: s['network']['state'] == 'home' and both(s), 90)
    open(W + '/A/conf/settings', 'r+').truncate(50); cut('A'); power('A'); wait('damaged settings file: the copy is used', lambda s: s['home']['configured'] and both(s), 90)
    do('mode', {'mode': 'local'}); wait('home again', lambda s: s['network']['state'] == 'home' and both(s), 90); time.sleep(4)
    cut('A'); cut('B'); router(); power('A'); power('B'); wait('start without a router: page on own network', lambda s: s['network']['state'] == 'fallback' and both(s), 90)
def noap():
    pair(); open(W + '/apfail.A', 'w'); do('mode', {'mode': 'standalone'})
    s = wait('own network cannot start: back home', lambda s: 'own-network-failed' in s['problems'] and both(s), 90)
    router(); time.sleep(20); os.remove(W + '/apfail.A'); wait('nothing works for a while, then own network does', lambda s: s['network']['state'] in ('standalone', 'fallback'), 90)
def twins(): auto(AUTO_STEP_MS='0') # both decide at the same moment
def auto(**env):
    setup(); power('A', **env); time.sleep(.2); power('B', **env); t = time.time()
    while time.time() - t < 90:
        r = sorted(open(f'{W}/{s}/conf/role').read().strip() if os.path.exists(f'{W}/{s}/conf/role') else '?' for s in 'AB')
        if r == ['follower', 'leader']: break
        time.sleep(1)
    check('new speakers sort out who is first', r == ['follower', 'leader'], r)
    l = 'A' if open(W + '/A/conf/role').read().startswith('l') else 'B'
    t = time.time(); s = None
    while time.time() - t < 60 and not (s and both(s)): s = state(l); time.sleep(.5)
    check('and find each other', bool(s and both(s)), s)
def security():
    pair(False); ip = state()['_ip']
    P = lambda b, h, m='POST', p='/api/v1/sound': http_(ip, p, b, m, h)[0]
    J = {'Content-Type': 'application/json'}
    check('foreign host name refused', P('{"swap":true}', dict(J, Host='evil.example.com')) == 403); check('form post refused', P('{"swap":true}', {'Content-Type': 'text/plain'}) == 415)
    check('.local accepted', P('{}', dict(J, Host='sharpstereo.local')) == 200)
    for b in ('{', '[]', '{"balance":999}', '{"gains_db":[1]}', '{"gains_db":"x"}', '{"nope":1}', '{"name":"a\\"b"}', '{"name":"a\\nb"}', '{"balance":"1"}', '[' * 4000): check('refused ' + b[:20], P(b, J) == 400, P(b, J))
    check('too large', P('x' * 9000, J) == 413)
    for b in ({'ssid': 'x' * 33, 'password': 'abcdefgh'}, {'ssid': 'x', 'password': 'short'}, {'ssid': 'x'}, {}): check(f'wifi refused {str(b)[:40]}', P(json.dumps(b), J, p='/api/v1/wifi') == 400)
    check('../ is not served', http_(ip, '/../../etc/passwd', raw=True)[0] == 404)
    s = subprocess.run(['ip', 'netns', 'exec', X + 'phone', 'python3', '-c', f'import socket,os\nc=[socket.create_connection(("{ip}",80)) for _ in range(60)]\nimport time;time.sleep(1)\n[x.close() for x in c]\nfor _ in range(300):\n s=socket.create_connection(("{ip}",80));s.send(os.urandom(300)+b"\\r\\n\\r\\n");s.close()\nu=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)\nfor i in range(2000): u.sendto(os.urandom(i%1400),("{ip}",47810)); u.sendto(os.urandom(i%600),("{ip}",5353))'])
    time.sleep(1); s = state(); check('still fine after junk', bool(s and both(s)) and open(W + '/A/log').read().count('version ') == 1, s)
    b = state('B')['_ip'] if state('B') else None
    ipb = json.loads(json.dumps(state()))['other_speaker']['ip']
    c, t = http_(ipb, '/', raw=True); check('second speaker\'s page leads to the first', c == 302, c); c, j = http_(ipb, '/api/v1/sound', {'swap': True}); check('second speaker refuses changes', c == 409 and j['error'] == 'not-leader', j)
    c, j = http_(ipb, '/api/v1/state'); check('second speaker\'s state', c == 200 and j['role'] == 'follower', j)
    http_(ip, '/api/v1/identify', {'speaker': 'other'}); time.sleep(.5); check('identify the other', led('B') == 'identify', led('B'))
    mac = run('ip', 'netns', 'exec', X + 'spA', 'cat', '/sys/class/net/wlan0/address').stdout.strip(); bare = mac.replace(':', '')
    open(W + '/A/run/scan.txt', 'w').write('bssid\n02:00:00:00:00:09\t2412\t-50\t[WPA2]\tKawa\n02:00:00:00:00:09\t2412\t-50\t[WPA2]\tKawa u S\\xc4\\x85siada\n')
    open(W + '/A/run/net.log', 'a').write(f'Kawa u Sąsiada, Kawa, {mac} {bare} {bare.upper()} {"".join(reversed([bare[i:i + 2] for i in range(0, 12, 2)]))} {bare[6:]} a1-b2-c3-d4-e5-f6 a1b2c3d4e5f6\nssid=Nieznana\nauth: SSID len 9, ssid Nieznana$x\naddr:192.168.1.22 channel 36 stays\n')
    r = subprocess.run(['ip', 'netns', 'exec', X + 'phone', 'curl', '-s', '--noproxy', ip, '-m', '20', f'http://{ip}/api/v1/report', '-o', W + '/report.tar']); l = run('tar', 'tf', W + '/report.tar').stdout; check('report', 'report/facts.txt' in l and 'report/stereod.log' in l, l)
    x = subprocess.run(['tar', '-xOf', W + '/report.tar'], capture_output=True).stdout.decode(errors='replace'); check('report has no names, keys or addresses', 'SharpStereo' not in x and key('SharpStereo', 'sharpstereo') not in x and '02:11:22' not in x)
    n = [i for i in ('Kawa', 'siada', 'Nieznana', bare, bare.upper(), bare[6:], 'a1-b2', 'a1b2', '192.168.1.') if i in x]; check('nor the neighbours, other spellings and home IP addresses', not n and 'channel 36 stays' in x, n)
def ask(name, kind):
    """What a phone at home hears when it asks for a name over multicast DNS: {address of the answerer: whole answer}."""
    code = """import socket, struct, sys, time
q = b''.join(bytes([len(p)]) + p.encode() for p in sys.argv[1].split('.')) + bytes(1) + struct.pack('>2H', int(sys.argv[2]), 1)
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(('', 5353)); me = socket.inet_aton('192.168.1.200')
s.setsockopt(0, socket.IP_ADD_MEMBERSHIP, socket.inet_aton('224.0.0.251') + me); s.setsockopt(0, socket.IP_MULTICAST_IF, me); s.setsockopt(0, socket.IP_MULTICAST_LOOP, 0); s.settimeout(.3)
for i in range(3):
    s.sendto(struct.pack('>6H', 0, 0, 1, 0, 0, 0) + q, ('224.0.0.251', 5353)); t = time.time()
    while time.time() - t < 1:
        try: d, a = s.recvfrom(4000)
        except socket.timeout: continue
        if d[2] & 128: print(a[0], d.hex())"""
    phone('home'); r = {}
    o = run('ip', 'netns', 'exec', X + 'phone', 'python3', '-c', code, name, str(kind))
    for l in o.stdout.split('\n'):
        if l: a, d = l.split(); r[a] = r.get(a, b'') + bytes.fromhex(d)
    if o.stderr: log(o.stderr)
    return r
def who(name): # the speakers whose answer is about exactly this name; other announcements may arrive meanwhile
    w = b''.join(bytes([len(p)]) + p.encode() for p in (name + '.local').split('.'))
    return {a for a, d in ask(name + '.local', 1).items() if w in d}
def names():
    setup(); router('Dom ąę', 'haslo-domowe'); n = dict(AP_NAME_DEFAULT='SharpStereo-4F2K', AP_PASSWORD_DEFAULT='abcdef123456')
    power('A', 'leader', **n); power('B', 'follower', **n)
    s = wait('named pair finds itself', lambda s: s['network']['state'] == 'standalone' and both(s))
    check('names', s['standalone']['ssid'] == 'SharpStereo-4F2K' and s['name'] == 'Sharp Stereo 4F2K' and s['address'] == 'sharpstereo-4f2k.local', s)
    do('wifi', {'ssid': 'Dom ąę', 'password': 'haslo-domowe'}); s = wait('both home', lambda s: s['network']['state'] == 'home' and both(s))
    a, b = s['_ip'], s['other_speaker']['ip']; q = [who(x) for x in ('sharpstereo-4f2k', 'sharpstereo-4f2k-2', 'sharpstereo')]; check('each speaker answers for its own name only', q == [{a}, {b}, set()], q, a, b)
    do('standalone', {'ssid': 'Sharp Salon', 'password': 'nowe-haslo-9'}); do('sound', {'name': 'Salon'}); time.sleep(5); s = wait('renamed', both); check('the address stays when the names change', s['name'] == 'Salon' and s['address'] == 'sharpstereo-4f2k.local' and conf('A') == conf('B'), s)
    cut('A'); cut('B'); power('A', **n); power('B', **n); s = wait('restart', lambda s: s['network']['state'] == 'home' and both(s)); check('names survive a restart', s['name'] == 'Salon' and s['standalone']['ssid'] == 'Sharp Salon' and s['address'] == 'sharpstereo-4f2k.local', s)
    button('A', 10.5); s = wait('10 s hold: back to the first Wi-Fi name', lambda s: s['standalone']['ssid'] == 'SharpStereo-4F2K' and s['network']['state'] == 'standalone' and both(s)); check('same address', s.get('address') == 'sharpstereo-4f2k.local', s)
def oldpair():
    """Settings written by version 1.0.1 (set OLD to its speakerd), then an update of one speaker after the other."""
    global BIN
    new, BIN = BIN, os.environ['OLD']; pair(); do('sound', {'name': 'Salon'}); time.sleep(5); c = conf('A'); n = dict(AP_NAME_DEFAULT='SharpStereo')
    check('really an old file', 'tag=' not in c)
    for x, m in (('B', 'second'), ('A', 'first')):
        cut(x); shutil.copy(new, f'{W}/{x}/prog/speakerd'); power(x, **n); time.sleep(6); s = wait(f'{m} speaker updated: pair is back', lambda s: s['network']['state'] == 'home' and both(s), 90)
    check('names, networks and address stay', s['name'] == 'Salon' and s['standalone']['ssid'] == 'SharpStereo' and s['home']['ssid'] == 'Dom ąę' and s['address'] == 'sharpstereo.local', s)
    check('sharpstereo.local still answers', who('sharpstereo') == {s['_ip']}); do('sound', {'balance': 10}); time.sleep(8); wait('changes still reach both', both); check('same settings on both', conf('A') == conf('B') and 'tag=\n' in conf('A'))
def twopairs():
    """Two first speakers of different pairs in one home. With SYSROOT (ARM libraries) the real shairport-sync runs too, under qemu-arm."""
    setup(); router('Dom', 'haslo-domowe'); root = os.environ.get('SYSROOT'); ip = {}
    for x, t in (('A', 'SharpStereo-4F2K'), ('B', 'SharpStereo-9XQZ')):
        if root:
            p = f'{W}/{x}/prog/shairport-sync'; os.rename(p, p + '.arm'); os.chmod(p + '.arm', 0o755); open(p, 'w').write(f'#!/bin/sh\nexec qemu-arm -L {root} {p}.arm "$@"\n'); os.chmod(p, 0o755)
        power(x, 'leader', AP_NAME_DEFAULT=t, AP_PASSWORD_DEFAULT='abcdef123456', **({'NO_AIRPLAY': '0'} if root else {}))
        t0 = time.time(); s = None
        while time.time() - t0 < 60 and not s: s = state(x); time.sleep(.5)
        http_(s['_ip'], '/api/v1/wifi', {'ssid': 'Dom', 'password': 'haslo-domowe', 'even_if_other_speaker_is_off': True})
        while time.time() - t0 < 90 and not (s and s['network']['state'] == 'home'): s = state(x) if on(x) else None; time.sleep(.5)
        ip[x] = s['_ip']
    log('at home', ip); time.sleep(12 if root else 3)
    for x, t in (('A', '4f2k'), ('B', '9xqz')): q = who(f'sharpstereo-{t}'); check(f'only pair {t} answers for its address', q == {ip[x]}, q, ip)
    q = ask('_sharpstereo._tcp.local', 12); check('an app finds both, by different names', b'Sharp Stereo 4F2K' in q.get(ip['A'], b'') and b'Sharp Stereo 9XQZ' in q.get(ip['B'], b''), q)
    if root:
        q = ask('_raop._tcp.local', 12); check('AirPlay shows both pairs', b'@Sharp Stereo 4F2K' in q.get(ip['A'], b'') and b'@Sharp Stereo 9XQZ' in q.get(ip['B'], b''), q)
        check('AirPlay leads each to its own speaker', b'sharpstereo-4f2k-airplay' in q[ip['A']] and b'sharpstereo-9xqz-airplay' in q[ip['B']], q)
        for x, t in (('A', '4f2k'), ('B', '9xqz')): r = who(f'sharpstereo-{t}-airplay'); check('and only that one answers for it', r == {ip[x]}, r)
        check('the host name of the machine is untouched', 'sharpstereo' not in os.uname().nodename)
def page():
    pair(False); o = '/tmp/page'; os.makedirs(o, exist_ok=True)
    phone('own'); r = subprocess.run(['ip', 'netns', 'exec', X + 'phone', 'node', TOP + '/test/page.js', 'http://192.168.77.1/', o], capture_output=True, text=True, timeout=100, env=dict(os.environ, NODE_PATH=run('npm', 'root', '-g').stdout.strip())); print(r.stdout, r.stderr[-1500:]); check('page', r.returncode == 0 and 'FAIL' not in r.stdout)
def presets():
    pair(); g = [1, 2, 3, 4, 5, -6, -7.5, 8, 10]; P = lambda b, m=None: do('sound/presets', b, m)
    c, j = P({'name': 'Kino ż', 'gains_db': g}); check('preset saved', c == 200 and j['sound']['presets'] == [{'name': 'Kino ż', 'gains_db': g}], c, j)
    check('on disk at once', 'Kino ż' in conf('A')); wait('second speaker knows the change', both); time.sleep(4); check('and has it on disk', conf('A') == conf('B'))
    c, j = P({'name': 'Kino ż'}); check('taken name', c == 409 and j['error'] == 'preset-exists', c, j); c, j = P({'name': 'Kino ż', 'replace': True}); check('replaced by what is set now', c == 200 and j['sound']['presets'][0]['gains_db'] == j['sound']['gains_db'], j)
    for b in ({}, {'name': ''}, {'name': 'x' * 33}, {'name': 'a\nb'}, {'name': 5}, {'name': 'x', 'gains_db': [1]}, {'name': 'x', 'gains_db': [99] * 9}): check(f'refused {str(b)[:30]}', P(b)[0] == 400, P(b))
    check('unknown preset', P({'name': 'nie ma'}, 'DELETE')[0] == 404)
    # the largest possible settings must still fit in one message
    router('D' * 32, 'haslo-domowe'); do('wifi', {'ssid': 'D' * 32, 'password': 'haslo-domowe'}); wait('longest home name', lambda s: s['network']['state'] == 'home' and s['home']['ssid'] == 'D' * 32 and both(s), 90)
    do('standalone', {'ssid': 'Sharp' + 'x' * 27, 'password': 'nowe-haslo-9'}); do('sound', {'name': 'n' * 40, 'gains_db': [-10] * 9, 'balance': -100})
    names = ['Kino ż'] + [f'{i}=\\"' + 'ą' * 14 for i in range(9)]
    for n in names[1:]: c, j = P({'name': n, 'gains_db': g}); check('added ' + n[:1], c == 200, c, j)
    c, j = P({'name': 'one more'}); check('full', c == 409 and j['error'] == 'presets-full', c, j)
    wait('all ten reach the second speaker', both); time.sleep(4); n = len(conf('A').encode()); check('same file on both', conf('A') == conf('B') and conf('A').count('preset=') == 10); check(f'{n} bytes, fits with a 10 digit revision', n + 9 + 13 < 1360, n)
    open(W + '/A/conf/settings', 'r+').truncate(900); cut('A'); cut('B'); power('A'); power('B')
    s = wait('damaged file and a power cut of both', lambda s: s['network']['state'] == 'home' and both(s), 90); check('presets kept in order', [p['name'] for p in s['sound']['presets']] == names, s)
    c, j = P({'name': names[4]}, 'DELETE'); check('one deleted', c == 200 and [p['name'] for p in j['sound']['presets']] == names[:4] + names[5:], j)
    c, j = http_(state()['other_speaker']['ip'], '/api/v1/sound/presets', {'name': 'x'}); check('second speaker refuses', c == 409 and j['error'] == 'not-leader', j)
    button('B', 10.5); s = wait('10 s hold resets the network', lambda s: s['standalone']['default_password'] and s['network']['state'] == 'standalone' and both(s), 90); check('and keeps the presets', len(s['sound']['presets']) == 9, s)
all_ = dict(page=page, presets=presets, first=first, modes=modes, hold=hold, hidden=hidden, router=router_, cuts=cuts, damage=damage, noap=noap, auto=auto, twins=twins, security=security, names=names, twopairs=twopairs, **({'oldpair': oldpair} if 'OLD' in os.environ else {}))
if len(sys.argv) == 2:
    log('==', sys.argv[1]); all_[sys.argv[1]]()
    bad = run('grep', '-lE', 'Sanitizer|runtime error', W + '/A/log', W + '/B/log').stdout; check('no memory errors', not bad, bad)
    if fails:
        for x in 'AB': print(f'--- speaker {x}'); print(run('tail', '-n', '45', f'{W}/{x}/log').stdout)
    if not os.environ.get('KEEP'): clean(); shutil.rmtree(W)
    print('FAILED: ' + ', '.join(fails) if fails else 'all passed'); sys.exit(bool(fails))
ps = [(n, subprocess.Popen([sys.executable, __file__, n], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)) for n in sys.argv[1:] or all_]
r = [(p.communicate()[0], p.returncode) for n, p in ps]
for o, c in r: print(o)
sys.exit(any(c for o, c in r))
