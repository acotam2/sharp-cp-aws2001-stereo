# How Sharp's software works

Notes on firmware 1.5.5, for anyone who wants to change something. All of it was seen on one pair, or read from the behaviour of its programs. Nothing here is Sharp's code.

## Basics

| | |
| --- | --- |
| Bootloader | U-Boot 2015.01, built 31 July 2023 |
| Kernel | Linux 4.9.27-rt18, 64-bit, `#66 SMP PREEMPT Fri Oct 20 18:35:42 CST 2023` |
| Programs | 32-bit ARM hard-float, glibc 2.23, BusyBox 1.24.1 |
| Bluetooth | MediaTek's build of Android's stack, `Q_1.0_2022_0327_01`. A2DP receiver, SBC |

The root file system is in memory. These survive a restart, and all are writable:

| Mount | Size | Free |
| --- | --- | --- |
| `/system` | 35.3 MB | 12.2 MB |
| `/system/etc` (also `/etc`) | 2.0 MB | 0.8 MB |
| `/data` | 43.0 MB | almost all |

`rcS` in `/system/etc/init.d` runs as root about 6 seconds after the kernel starts. It mounts a USB stick at `/mnt/usb`, runs every `S??*` file in that folder, and then starts the sound programs:

| Program | Job |
| --- | --- |
| `source_mngr.bin` | Starts the players and decides which one plays |
| `a2dp_player.bin` | Bluetooth music |
| `btmanager`, `btservice` | The Bluetooth stack |
| `ws_service.bin` | The link to the Sharp TV, over Wi-Fi Direct |
| `ui_manager.bin` | Button actions, and the amplifier's mute and tuning |
| `led_manager.bin`, `input_manager.bin` | Light and button |

### Building programs for it

- Dynamic programs must need glibc 2.23 or older. `zig cc -target arm-linux-gnueabihf.2.23` does that. Static ones with musl work too.
- There is no `libgcc_s.so.1`. glibc needs it for `pthread_cancel`, so bring one.
- Memory overcommit is off, and threads get 256 KB of stack. A program that reserves a lot fails even when memory is free.
- BusyBox has no `which`, `head`, `readlink` or `nc`. Its `tar` can only unpack.

## Running your own code from a USB stick

The start script `S10factorymode` looks for a file named `usbfactorymode` on the stick. If there is one, it waits until the Bluetooth player runs and then **runs that file as root**. No serial port is needed, and nothing in the flash changes. Anyone with a stick and access to the speaker can do this.

- The stick needs an MBR partition table and one FAT32 partition. A stick without a partition table is detected but not mounted.
- Use Unix line endings and no file extension.
- The script calls the file in an endless loop without a pause. End the loop with `killall S10factorymode`.
- Do the real work in the background from a copy in memory, so that the stick can be unmounted.
- A stick can drop off and come back as `sdb1`, so don't count on `sda1`.

A smallest example:

```sh
#!/bin/sh
killall S10factorymode
{ date; uname -a; free; } > /mnt/usb/it-ran.txt
sync
```

To start something at every power-on, add your own `S??name` file to `/system/etc/init.d`. **It must return at once.** A start file that hangs keeps the sound programs and the serial login from starting.

## Sound

- Bluetooth plays to the ALSA name `mtkhw`, which is `hw:0,5`: 48 kHz, stereo, 32 bit.
- `asound.conf` is in `/system/usr/app/ws_speaker`. Its software equaliser isn't in Bluetooth's path.

**Getting Bluetooth's sound.** Load `snd-aloop.ko`, which is in the firmware. Cover `asound.conf` with a changed copy in memory (`mount -o bind`) in which `mtkhw` is the loopback card. The stock player then plays into the loopback, and your program reads the full stereo signal from its other end. Cover `/system/etc/alsa.conf` with a copy of itself as well: the changed file makes running programs read their sound settings again.

**Waking the amplifier.** Write `CONNECTED` to `/etc/init.d/a2dp_state`. Within a second or so `ui_manager` loads the tuning and the limiter, unmutes, and turns the light blue, with no phone connected. `amp_state` then reads `UNMUTE`. Write `IDLE` to undo it. These two files and `p2p_state` are in flash and are rewritten all the time. Cover them with copies in memory if you use them.

## Bluetooth

The player reads commands from the named pipe `/data/bt_a2dp_fifo`, one line each time it is opened. Leave more than a second between two commands, or the second is lost.

| Command | What it does |
| --- | --- |
| `PAIRING` | Drops the phone. Visible and connectable to all for 120 s. Sending it again doesn't make it longer |
| `STARTCONNECT` | Known phones can connect |
| `STOPPAIR` | Invisible and unconnectable. Doesn't drop the phone |
| `STOPCONNECT` | Drops the phone, then the same |

`a2dp_state` reads `PAIRING`, `CONNECTED` or `IDLE`. The player allows one phone and stops accepting others once it has one.

`STOPPAIR` sounds like the right thing to end a connection with and isn't: it makes the speaker disappear.

## Wi-Fi

- `wpa_supplicant` runs on `wlan0`. It refuses plain passwords: `ASCII passphrase not supported`. Give it the 64-digit key from `wpa_passphrase`.
- `add_network` doesn't always return 0, so use the number it prints. `enable_network` is needed.
- The stock action script gets an address with `udhcpc` when it connects.
- `hostapd` on `ap0` makes an access point, and 5 GHz channel 36 works. It rejects `ieee80211n=1` as an unknown setting.
- After power-on there is little randomness, and `hostapd` turns the first clients away with `Not enough entropy in random pool`. This project adds some from timing jitter.
- Without a router there is no default route, so mDNS fails. Add `route add -net 224.0.0.0 netmask 240.0.0.0 dev ap0`.
- The access point and the client share one radio and must be on the same channel. A full scan leaves the channel for three seconds, which is audible. Scan one channel at a time while music plays.

## Button

Stock actions: a short press starts pairing with a TV, three presses start a test mode, and a long press resets. According to the program, that reset copies factory versions over four files in flash: both `wpa_supplicant` configs, `p2p_cfg80211.conf` and `ws_spk_cfg.ini`. This project takes the button for itself and never passes a press on.

## Security

- Root has **no password**, on the serial port and over telnet, and `rcS` starts `telnetd` at every start. Out of the box this only matters once the speaker joins a network, which the stock software does only with a TV. **If you join it to Wi-Fi by hand, run `killall telnetd` first.** This project does it every minute.
- `S99telenetd` starts a program that doesn't exist. Removing that file doesn't turn telnet off.
- `K50sshd` would start an SSH server. Its settings allow a login with an empty password.
- The kernel, OpenSSL and the Bluetooth stack are old and get no fixes. Treat the speaker as an untrusted device on your network.

## Still unknown

- The exact chip, and what the kernel image in `KERNEL1` is for. It may be a recovery or update system.
- The format of update files, whether they are signed, and what Sharp's update button and an update through the TV do to an installed version of this software. An update could remove it, or fail.
- The protocol between TV and speaker.
