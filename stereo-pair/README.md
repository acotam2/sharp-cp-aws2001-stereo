# Stereo pair for two Sharp CP-AWS2001 speakers

The folder `speaker` holds everything a speaker needs. `start.sh` starts it, `stop.sh` stops it. Nothing is written to that folder, and a reboot undoes the rest.

| File | What it does |
| --- | --- |
| `speakerd` | Runs the speaker: network and modes, web page and API, button, LED, and the two programs below |
| `stereod` | Splits left and right, sends one channel over Wi-Fi, keeps both speakers in time. Equaliser, balance and swap |
| `shairport-sync` | Classic AirPlay receiver, version 5.9 with `src/shairport-sync.patch` |
| `www/index.html` | The page |
| `net.sh`, `audio.sh`, `report.sh` | Jobs that `speakerd` calls: Wi-Fi, preparing the sound, collecting a report |

Settings are in `CONFIG_DIR`, logs in `/tmp/stereo-run`. The top of `start.sh` lists the variables.

## Modes

- **Local:** both speakers are on your home Wi-Fi.
- **Standalone:** the first speaker makes its own network, such as `SharpStereo-4F2K`, and the second joins it. Your phone joins it for AirPlay. Bluetooth works in both modes.

Each new pair has its own four characters, which the USB stick makes up once. The same ones are in the AirPlay name (`Sharp Stereo 4F2K`) and the address (`sharpstereo-4f2k.local`), so two pairs can share a home. The address stays when the names are changed on the page. Pairs from before this, and speakers started without a stick, use `SharpStereo` and `sharpstereo.local`.

Phones use the first speaker for Bluetooth. The second one is hidden while it has the first: phones cannot see it or connect to it. If the first speaker is gone for 3 minutes, or this software stops, it can be reached again.

If home Wi-Fi fails in local mode, the speakers start their own network until it is back. A new home network is saved only once it has worked. So a wrong password or a dead router never makes the page unreachable for good.

The button and the light are explained on the page under "Button and light". The API is in [docs/API.md](../docs/API.md).

## Known limits

- The page has no password. Anyone on the same network can change the settings.
- If the second speaker is off while you change the home Wi-Fi, switch to standalone once with both on. It joins there and learns the change.
- After a 10 second reset of one speaker while the other is off, reset the other one too.
- A short press no longer starts the stock TV pairing.

## AirPlay delay

Classic AirPlay phones send sound as it is made and ask for it to be played 2 seconds later. `speakerd` overrides that with `airplay_delay_ms` (default 500), using shairport-sync's `latencies.default`. Sound then goes to `stereod` 40 % of the delay (at most 0.5 s) before it is heard; the rest is the time to get lost packets again. A Wi-Fi stall on the phone's side longer than the other 60 % is heard as a gap. At 2000 the phone's own figure is used, which films with a picture probably need.

## Building

`../third-party/build.sh` builds everything here, with the libraries. The target is 32-bit ARM hard-float with glibc 2.23, using `zig cc` 0.17.1. To rebuild only `stereod` and `speakerd` after a change, run `build.sh` in this folder.

- Libraries, all static: alsa-lib 1.2.12, FFmpeg 7.1.1 (only the `alac` and `pcm_s16be` decoders), Mbed TLS 2.28.9, libconfig 1.7.3, popt 1.19.
- `shairport-sync` 5.9 with `src/shairport-sync.patch`: every pause and skip empties what `stereod` holds, and the clock settles faster.
- `lib/libgcc_s.so.1` comes from Ubuntu 16.04 armhf (`libgcc1` 6.0.1).

## Tests

They run on a Linux PC and need `/tmp/stereod.host` (`gcc -O2 -o /tmp/stereod.host src/stereod.c -lm -lpthread`) and `/tmp/speakerd.host` (`gcc -O1 -g -fsanitize=address,undefined -o /tmp/speakerd.host src/speakerd/*.c`).

- `test/sim/sim.py`: two speakers, a router and a phone in network namespaces. Wrong passwords, lost routers, power cuts, junk traffic, the page in a browser, and two pairs in one home. `OLD` (speakerd 1.0.1 for the PC) adds the update of an old pair; `SYSROOT` (ARM libraries, with qemu-arm) adds the real AirPlay receiver. Needs root, iproute2, dnsmasq, busybox and Playwright.
- `test/airplay-delay/`: a stand-in for an iPhone, and how long play, pause and skip take with lost and stalled packets.
- `test/dsp.c`, `test/forward.sh`: equaliser curves, and both speakers following the sound settings.
- `test/run.sh`, `restart.sh`, `airplay.sh`: timing between the speakers with different clock speeds and a bad network.

Licences: see [THIRD-PARTY-LICENSES.txt](../THIRD-PARTY-LICENSES.txt).
