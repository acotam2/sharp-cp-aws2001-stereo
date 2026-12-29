# USB stick versions of the stereo software

`build.sh SOFTWARE_DIR` packs the stereo software from a folder into `dist/`:

| Package | What it does |
| --- | --- |
| `stereo-portable.zip` | Runs from memory. Settings are kept on the stick. Without the stick, the next start is stock |
| `stereo-install.zip` | Installs, or updates an installed version. Does nothing if that version is already there |
| `stereo-uninstall.zip` | Removes everything that was installed |
| `stereo-backup.zip` | Copies the flash to `speaker-backups/<ID>` on the stick and checks the copy. Changes no files on the speaker |
| `stereo-restore.zip` | Puts `/data` and `/system/etc` back from such a backup of the same speaker |

Use: unpack a package to the top level of a stick with an MBR partition table and one FAT32 partition, plug it in, **then** power the speaker on. Two rising notes mean done, and the stick can come out. Three low notes and a blinking light mean it failed; `stereo-report….txt` on the stick says why, without names, passwords or addresses. A stick plugged into a running speaker does nothing until the next power-on.

`build.sh` puts the notices in `../THIRD-PARTY-LICENSES.txt` into every package. `LICENSES` names another file.

## How it works

- The stock `S10factorymode` looks for a file named `usbfactorymode` on the stick and runs it as root once the Bluetooth player is up. Ours stops the stock loop, copies itself to memory and unmounts the stick.
- Before changing anything, it checks the kernel, firmware build, model, amplifier and Bluetooth player, and the SHA-512 of the package.
- Roles: with `ROLE=auto`, the first speaker a stick meets becomes the leader and the second the follower. `stereo/speakers.txt` on the stick remembers them by Wi-Fi address. The first speaker also makes up the Wi-Fi name and password in `stereo-settings.txt`.
- The name is made once per pair, such as `SharpStereo-4F2K`, and survives updates. A stick or an installed speaker from before 1.1 keeps `SharpStereo`. With a fixed `ROLE` nothing is made up, because a second stick could not know it.
- Installed files: `/data/stereo`, plus one start file, `/system/etc/init.d/S95stereo`. No stock file is changed, and U-Boot and the kernel are not touched. `S95stereo` only starts a background program, so the stock software always starts first.
- An update goes into its own folder. It replaces the old version only after its `start.sh` succeeds; otherwise the old version comes back.
- After three starts in a row that end within a minute of loading, one start stays stock.
- Stock telnet, which gives root without a password, is stopped at each start. A file `keep-telnet` in the settings folder prevents that.
- `a2dp_state`, `amp_state` and `p2p_state` are covered with copies in memory, so running the software does not write them to flash.

## The backup stick

- It copies all nine partitions Linux sees (`mtd0` to `mtd8`), and `/data` and `/system/etc` as tar files. These two folders are all that the installer changes. The first 1.25 MiB of the flash can't be read from Linux.
- `/data` and `/system` are read-only while it copies, so the flash stays still. `/system/etc` is always in use and stays writable.
- Each file is compared with a fresh read of the flash, after the stick was unmounted and mounted again. What differs is copied again, four times at most.
- LED on the back: white blinking while copying, steady green when it is done and the stick is released, fast red blinking if it failed.
- An earlier backup is never overwritten. A folder that ends in `-unfinished` is not a backup.
- `tools/savetree.c` writes the tar files, because the speaker's BusyBox can only unpack them. `tools/build.sh` compiles it.
- Never publish a backup: it holds Sharp's software, and possibly Wi-Fi passwords and pairing keys.
- `test/backup.sh` tests it on simulated speakers.

## The restore stick

- `stereo-restore.txt` on the stick must name the backup folder, such as `RESTORE=0ea1b2`, where `0e` is constant, and `a1b2` is the unique ID stored in the firmware. It is the same to the ID on bluetooth connection on original software. The name is taken out when the restore is done, so a stick left in does nothing at the next power-on.
- Before it changes anything it copies the two tar files to memory and checks: same speaker, same firmware, SHA-512, and that the start scripts are in the backup.
- It removes the stereo start file first, so a speaker that loses power halfway starts as stock. Starting with the stick again finishes the job.
- `tools/puttree.c` replaces each file in one step, removes what the backup doesn't have, and then compares everything. It leaves alone what is already right, sockets, and the three state files of the stock software. `tools/build.sh` compiles it.
- It writes files only, never raw flash, the bootloader, the kernel or the rest of `/system`. The `.bin` files of a backup are not used.
- LED on the back: yellow blinking while it works, green and blue in turn when done, fast red blinking if it failed.
- `test/restore.sh` tests it on simulated speakers, with a power cut before every single change.

## What the stereo software must provide

`start.sh` and `stop.sh`. `start.sh` gets `CONFIG_DIR`, and for the first start `ROLE_DEFAULT`, `AP_PASSWORD_DEFAULT` and `AP_NAME_DEFAULT`; it returns within 120 s, 0 meaning it runs. It keeps settings only in `CONFIG_DIR`, as files without subfolders, and writes nothing in its own folder.

## Tests

`test/suite.sh` runs all scenarios on simulated speakers with the real stock start script (not included: set `STOCK` to `init.d/S10factorymode` from the `etc.tar` of your own backup) and stand-ins for sound, Wi-Fi and the stereo programs: portable, install, update, failed update, uninstall, wrong model, damaged stick, repeated crashes, and power cuts after every `sync`. `test/real.sh` does the same with the real start and stop scripts and web server, compiled for the PC. Limits: the simulation uses dash and BusyBox 1.36 where the speaker has BusyBox 1.24, an ext4 stick instead of FAT32, and a power cut does not lose data that was still waiting to be written.

## Proven on both speakers

The USB start at power-on, the sounds, letting go of the stick, picking the roles, the portable version up to 1.1.0, making a backup, installing 1.1.0, uninstalling and restoring.

## Not yet proven on a speaker

- Updating an installed version, and version 1.1.1 itself.
- The made-up Wi-Fi names, and saving settings back to the stick in portable mode. That only happens while the stick is plugged in.
