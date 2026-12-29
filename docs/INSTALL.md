# How to put it on your speakers

Read [Before you start](../README.md#before-you-start) first. Then do the steps in this order: **backup, try, install**. Allow about an hour. Everything happens with one USB stick, and a stick only does something when the speaker is powered on with the stick already in it.

- [What you need](#what-you-need)
- [1. Prepare the stick](#1-prepare-the-stick)
- [2. Back up both speakers](#2-back-up-both-speakers)
- [3. Try it without installing](#3-try-it-without-installing)
- [4. Install it](#4-install-it)
- [Using the speakers](#using-the-speakers)
- [Updating](#updating) · [Uninstalling](#uninstalling) · [Restoring a backup](#restoring-a-backup)
- [When something goes wrong](#when-something-goes-wrong)

## What you need

- Two Sharp CP-AWS2001 speakers with firmware 1.5.5. You don't have to check the version: the sticks do, and on any other version they stop with three low notes and change nothing.
- A USB stick with at least 1 GB free. **Preparing it erases it.**
- A way to plug the stick in. The speaker's port is **micro-USB** and marked **SERV**. Use a stick with a micro-USB plug, or an ordinary stick with a *USB OTG* cable or adapter for micro-USB. You don't have to open the speaker.
- A PC, and a phone with Bluetooth or AirPlay.
- The packages from the [latest release](../../../releases/latest). You don't need to unpack them yet.

Label the speakers, for example with tape: **first** and **second**. The first plays left and is the one your phone connects to. The second plays right.

## 1. Prepare the stick

The speaker only reads a stick with an **MBR** partition table and **one FAT32 partition**. Many new sticks aren't like that.

- **Windows:** use [Rufus](https://rufus.ie). Choose the stick, *Non bootable*, partition scheme *MBR*, file system *FAT32*, and press Start.
- **macOS:** in Disk Utility choose *View → Show All Devices*, select the stick itself and not the volume below it, then *Erase* with *MS-DOS (FAT)* and *Master Boot Record*.
- **Linux:** with `fdisk`, make a DOS partition table with one partition of type `c`, then run `mkfs.vfat -F 32` on that partition.

**How to put a package on the stick:** unpack the zip to the *top level* of the stick. The file `usbfactorymode` must be directly on the stick, not inside a folder. When you change to another package, unpack it over the old one and replace all files. Eject the stick before you pull it out of the PC.

> Going from portable to install, or updating? Use the same stick and don't erase it. It remembers which speaker is which.

## 2. Back up both speakers

Package: `stereo-backup-….zip`. It needs about 200 MB on the stick for each speaker. It changes no files on the speaker.

1. Unplug the first speaker from power. Put the stick in the port marked **SERV**. Then plug the power in. Don't play anything.
2. Wait. The light blinks **white** slowly while it copies, about 3 to 5 minutes.
3. **Steady green and two rising notes:** the backup is complete and has been compared with the speaker. Unplug the speaker and take the stick out.
4. Do the same with the second speaker.
5. Copy the folder `speaker-backups` to your PC. It has one folder for each speaker, named after the end of its Wi-Fi address, such as `a1b2c3`. Note which is which.

**Fast red blinking and three low notes** mean it failed. `stereo-report….txt` on the stick says why.

Keep these backups private. They hold Sharp's software and may hold Wi-Fi passwords and Bluetooth keys. The first 1.25 MiB of the flash isn't included, because Linux on the speaker can't read it. This project never writes there.

## 3. Try it without installing

Package: `stereo-portable-….zip`. It runs from memory. Start a speaker without the stick and it is Sharp's own again.

1. Turn Bluetooth off on your phone, so that it doesn't connect in the middle.
2. Unplug both speakers. Put the stick in the **first** one and plug the power in.
3. Wait up to two minutes for **two rising notes**. Then pull the stick out. The speaker keeps running.
4. Do the same with the **second** speaker.
5. Put the stick in your PC and open `stereo-settings.txt`. The first speaker has written the name and password of your speakers' own Wi-Fi there, such as `SharpStereo-4F2K`.
6. Wait two minutes. Both lights should be steady **blue**.
7. Join that Wi-Fi with your phone. If the phone says there is no internet, stay connected. Open **http://192.168.77.1**.
8. Turn the volume down, then play something with AirPlay. The speaker is called `Sharp Stereo` and your four characters.
9. For Bluetooth, turn Bluetooth back on and hold **PAIR** on the first speaker for 3 seconds. The light blinks purple, and for 2 minutes your phone can find the speaker.
10. On the page, under **Home Wi-Fi**, choose your network. After about a minute the lights turn **green**. Join your home Wi-Fi with the phone too. The page is now at an address such as `http://sharpstereo-4f2k.local`, which the page showed you before.

In portable mode, settings are saved only while the stick is in the speaker. To keep them, put the stick back for ten seconds after a change.

Play around for a day or so before you install it.

## 4. Install it

Package: `stereo-install-….zip`. Use the same stick. Start with the only one speaker before installing it to another, so that a problem doesn't hit both.

1. Unplug the second speaker. Put the stick in and plug the power in.
2. **Don't cut the power** until you hear the two rising notes. Then take the stick out.
3. Unplug the speaker and plug it in again **without the stick**. After about two minutes the light should be on.
4. If it is, do the same with the first speaker.
5. Set your home Wi-Fi on the page once more. The settings are now kept in the speakers.
6. On the page, change the password of the speakers' own network.

What it changes: it adds the folder `/data/stereo` and one start file, `/system/etc/init.d/S95stereo`. None of Sharp's files is replaced, and Sharp's software always starts first. If the speaker is switched off or fails three times in a row within a minute of starting, the next start is Sharp's own.

## Using the speakers

### The PAIR button, on either speaker

| | |
| --- | --- |
| Short press | Switches between home Wi-Fi (*local*) and the speakers' own network (*standalone*) |
| Hold 2 to 3 seconds, let go | Disconnects the current phone. Every phone can find the first speaker for 2 minutes |
| Hold 10 seconds | Forgets the Wi-Fi settings and starts the speakers' own network with its first password. Sound settings stay |

The button no longer starts pairing with a Sharp TV.

### The light

| Light | Meaning |
| --- | --- |
| Green | On your home Wi-Fi |
| Blue | On the speakers' own network |
| Green or blue, blinking | Connecting |
| Green or blue, with a short red blip | The second speaker is missing |
| Yellow, slow blinking | Home Wi-Fi isn't available. Join the speakers' own network to fix it |
| Yellow, fast blinking | No home Wi-Fi is set yet |
| Purple | Phones can find the speaker and pair |
| Red, short blink every 2 seconds | This speaker is looking for the other one |
| Red, blinking for a few seconds | The Wi-Fi password was refused |
| Red, fast blinking | Sound could not be started |
| Red and white | Wi-Fi settings are being reset |
| White, blinking | You pressed *Flash* on the page to see which speaker it is |

While a stick is working, the light and the sounds mean this:

| Stick | Working | Done | Failed |
| --- | --- | --- | --- |
| All | | Two rising notes | Three low notes |
| Backup | White, slow blinking | Steady green | Red, fast blinking |
| Restore | Yellow, slow blinking | Green and blue in turn | Red, fast blinking |

### Good to know

- **Bluetooth:** connect to the first speaker only. The second is hidden from phones while it has the first. One phone at a time, because Sharp's Bluetooth player allows no more.
- **Films:** Bluetooth sound comes about 0.15 s later than on a stock speaker. AirPlay reacts in half a second, but a film's sound may then come before the picture. Choose *2 s* under **AirPlay delay** for films, or *1 s* if AirPlay drops out.
- **Wrong password, or a dead router?** The speakers go back to their own network by themselves within a few minutes, so you can always reach the page.
- **Networks need a password of the WPA kind.** Networks with a login page, as in hotels, won't work. Use standalone mode there.
- **The speakers' own network** uses 5 GHz channel 36 if possible. If the speaker insists on a country, the software gives it Poland's radio rules, because that is where it was made. Outside Europe, check that your country allows this, and change `country_code` in `stereo-pair/speaker/net.sh` before building if it doesn't.
- Sharp's software opens a telnet login without a password at every start. This software closes it.

## Updating

Unpack the newer install package onto the same stick and start each speaker from it, as in step 4. Both speakers must have the same version. If the new version doesn't start, the old one comes back. Updating hasn't been tried on real speakers yet.

## Uninstalling

Package: `stereo-uninstall-….zip`. It removes everything the installer added.

1. Unplug the speaker, put the stick in and plug the power in.
2. Wait for two rising notes and take the stick out.
3. Unplug the speaker and plug it in again. It is Sharp's own again.
4. Do the same with the other speaker.

You don't need a backup for this. It leaves Sharp's settings as they are now.

## Restoring a backup

Package: `stereo-restore-….zip`. It puts the two folders the installer changes, `/data` and `/system/etc`, back to how they were in the backup. That includes Sharp's own settings.

1. Unpack the package onto the stick. The backup must be in `speaker-backups` at the top level of the stick, so for example `speaker-backups/a1b2c3`.
2. Open `stereo-restore.txt` and write the folder's name after the equals sign: `RESTORE=a1b2c3`. For both speakers, write both names with a space between them.
3. Unplug the speaker, put the stick in and plug the power in.
4. The light blinks **yellow** while it works. **Don't cut the power.** Green and blue in turn, and two rising notes, mean it's done.
5. Take the stick out and restart the speaker.

A speaker only accepts its own backup, made with the backup stick. If the power did go out, start it with the stick again to finish. This can't help a speaker that no longer starts.

## When something goes wrong

**Three low notes.** Open `stereo-report….txt` on the stick. The first lines say what happened. *Not supported* means that your speaker has other firmware or is another model, and nothing was changed.

**Nothing happens, no notes after two minutes.** The speaker probably can't read the stick. Check that it has an MBR partition table and one FAT32 partition, and that `usbfactorymode` is at its top level and has no `.txt` at the end. Try another stick. Plug it in *before* the power.

**The light works, but the page doesn't open.** Are you on the same network as the speakers? Try both: your home Wi-Fi, and the speakers' own with `http://192.168.77.1`. Turn mobile data off if the phone avoids a Wi-Fi without internet. If neither works, hold PAIR for 10 seconds and wait two minutes for the speakers' own network.

**After that 10 second reset, the speakers don't find each other.** If one was off at the time, reset it the same way.

**The second speaker is missing after a change of Wi-Fi.** If it was off while you changed it, switch both to standalone once. It learns the change there.

**The speaker doesn't start normally any more.** Take the stick out and unplug the speaker for ten seconds. If it starts but misbehaves, use the uninstall stick, then the restore stick. If it doesn't start at all, you have to open it and connect a USB-to-serial adapter: see [FLASH.md](FLASH.md). That part has never been needed or tried.

**Asking for help.** [Open an issue](../../../issues) and attach the report from the bottom of the speakers' page (both speakers) or `stereo-report….txt` from the stick. They leave out passwords, network names and addresses, and hold none of Sharp's programs. Look through them before you post them anyway. **Never post a backup.**
