# Sharp CP-AWS2001 as a stereo pair

The Sharp CP-AWS2001 is a pair of small wireless speakers meant as rear speakers for Sharp TVs. Without such a TV, each one is a separate mono-style Bluetooth speaker. This project turns the two into **one stereo pair for Bluetooth and AirPlay**, with nothing but a USB stick.

- Connect your phone to one speaker. It plays left, and the other plays right, in time with it.
- Bluetooth and classic AirPlay. Whichever you start last plays.
- Works on your home Wi-Fi, or on a network the speakers make themselves.
- A web page on the speaker for equaliser, balance, left/right swap, Wi-Fi and names, with an [API](docs/API.md) for apps.
- The PAIR button and the light show and switch the mode.
- Try it from the stick without installing anything. Install it only if you like it.

**[→ How to put it on your speakers](docs/INSTALL.md)** · [Downloads](../../releases/latest)

<img src="docs/page.png" width="260" alt="The speakers' web page, with the mode and the equaliser">

## Is it for my speakers?

| | |
| --- | --- |
| Model | Sharp CP-AWS2001, both speakers of the pair |
| Firmware | 1.5.5 (kernel built on 20 October 2023). The sticks check this and refuse anything else without changing it |
| Not for | The CP-AWS0101 subwoofer, or other Sharp speakers |

You need a PC and a USB stick that fits a micro-USB port, directly or with a USB OTG cable. You don't have to open the speakers.

## Before you start

- **This is an unofficial hobby project.** It isn't made, approved or supported by Sharp or MediaTek. It may end your warranty. You use it at your own risk.
- **It has run on one pair of speakers only.** See [what has been tested](#what-has-been-tested).
- **A speaker that no longer starts needs a serial adapter to repair**, and writing a raw flash backup back that way has never been tried. The restore stick needs a speaker that still starts. The installer doesn't touch the bootloader, the kernel or any of Sharp's files, so this is unlikely, but nobody can promise it.
- **The web page has no password.** Anyone on the same Wi-Fi can change the settings, so don't use it on a network you share with strangers.
- TV sound while the pair is running, and Sharp's firmware updates after installing, are untested.

## What has been tested

| | On real speakers | In simulation |
| --- | --- | --- |
| Portable version | 1.1.0 and earlier, on one pair | 1.1.1 |
| Backup stick | Yes, on both speakers | 1.1.1 |
| Install | 1.1.1, on both speakers | 1.1.1, with power cuts at each step |
| Uninstall, restore | Yes | 1.1.1, with power cuts at each step |
| Updating an installed version | **Not yet** | 1.1.1, with power cuts at each step |

**1.1.1, the version you can download, has run on a real speaker only as an install version.** Its programs are byte for byte the 1.1.0 ones, where all scenarios were tested. Only the version number, the two kinds of reports and the notices in the packages changed.

If you try it, please [open an issue](../../issues) and say how it went, also when everything worked.

## What is in here

| Folder | Contents |
| --- | --- |
| [docs/INSTALL.md](docs/INSTALL.md) | Backup, trying, installing, removing, what the lights mean, and what to do when something fails |
| [docs/HARDWARE.md](docs/HARDWARE.md) | What is inside the speaker |
| [docs/FIRMWARE.md](docs/FIRMWARE.md) | How Sharp's software works, and the tricks this project uses |
| [docs/FLASH.md](docs/FLASH.md) | Flash map, full backup over serial, and what is known about repair |
| [docs/API.md](docs/API.md) | The speakers' local HTTP API |
| [stereo-pair/](stereo-pair) | The software that runs on the speakers |
| [usb/](usb) | The sticks: portable, install, uninstall, backup, restore |
| [third-party/](third-party) | Builds the libraries and the AirPlay receiver from source |
| [tools/flashcheck.py](tools/flashcheck.py) | Checks a flash backup made over serial |

## Building it yourself

On Linux with the tools listed at the top of `third-party/build.sh`:

```sh
pip install ziglang==0.17.1
third-party/build.sh          # libraries, AirPlay receiver, stereod, speakerd
usb/build.sh                  # the five packages, into usb/dist/
```

The build is reproducible: it ends by comparing its programs with those in the release, and they should be identical.

## Licence

The code and documents here are under the [MIT licence](LICENSE). The packages also contain Shairport Sync, FFmpeg, alsa-lib, libconfig, Mbed TLS, popt, libgcc and musl under their own licences: see [THIRD-PARTY-LICENSES.txt](THIRD-PARTY-LICENSES.txt). Each release has their source code.

This repository contains none of Sharp's or MediaTek's software. Please keep it that way: don't post flash backups or files copied from a speaker in issues or pull requests. A backup can also hold your Wi-Fi password.

Sharp and AQUOS are trademarks of Sharp Corporation. AirPlay is a trademark of Apple Inc. They are named here only to say what this works with.
