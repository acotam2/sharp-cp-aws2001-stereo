# Flash map, serial backup and repair

You need this page only to change the flash yourself, or if a speaker no longer starts. For a normal backup, use the [backup stick](INSTALL.md#2-back-up-both-speakers).

## Map

U-Boot, the kernel and `/proc/mtd` agree on it.

| Linux | Name | Start | Size | Contents |
| --- | --- | --- | --- | --- |
| – | – | 0x0000000 | 0x0140000 (1.25 MiB) | CIS, with the partition table. Not visible in Linux |
| mtd0 | IPL0 | 0x0140000 | 0x0060000 (384 KiB) | First loader |
| mtd1 | IPL1 | 0x01A0000 | 0x0060000 (384 KiB) | **Blank.** The first loader has no spare copy |
| mtd2 | UBOOT0 | 0x0200000 | 0x0140000 (1.25 MiB) | U-Boot |
| mtd3 | UBOOT1 | 0x0340000 | 0x0140000 (1.25 MiB) | The same as UBOOT0. Whether it is ever used is unknown |
| mtd4 | ENV | 0x0480000 | 0x00C0000 (768 KiB) | U-Boot settings. Different in each speaker |
| mtd5 | KERNEL0 | 0x0540000 | 0x0340000 (3.25 MiB) | The kernel that starts |
| mtd6 | KERNEL1 | 0x0880000 | 0x0A80000 (10.5 MiB) | Another, larger kernel image. Purpose unknown |
| mtd7 | CKB | 0x1300000 | 0x0060000 (384 KiB) | Unknown |
| mtd8 | UBI | 0x1360000 | 0x6CA0000 (108.6 MiB) | Volumes SYSTEM, ETC and DATA. Different in each speaker |

On the two speakers of the test pair, everything except ENV and UBI was identical.

## Start-up

1. The first loader sets up the memory and loads U-Boot from UBOOT0.
2. U-Boot runs `nand read 0x21000000 KERNEL0;bootm 0x21000000`. It checks the kernel's checksum. No signature check was seen.
3. The kernel reads the partition table from the CIS. `/init` mounts the three volumes and runs `rcS`.

`bootdelay` is 0, but pressing Enter repeatedly while you switch the power on stops at `MTK #`.

## Never run these

| Where | Command | Why |
| --- | --- | --- |
| U-Boot | `nand scrub`, `nand erase.chip`, `nand markbad`, `writecis` | Can destroy bad-block marks, the partition table or the way back in |
| U-Boot | `ustar`, `pc_upgrade`, `ubi` | Run update tools, or may write as soon as they start |
| U-Boot | `saveenv` | Replaces the settings. Without `mtdparts` in them the kernel isn't found |
| Anywhere | Writing to the first 1.25 MiB or mtd0 to mtd4 | U-Boot is the only way to repair the rest |

## A complete backup, with serial

The backup stick leaves out the first 1.25 MiB. To have those too, you have to [open the speaker](HARDWARE.md#serial-console) and connect a USB-to-serial adapter at 115200 baud, 8N1, and a terminal that writes a log. This was done on both test speakers.

Stop at `MTK #` and run this. It only reads:

```
nand info
nand read 0x21000000 0x0 0x140000; crc32 0x21000000 0x140000
md.b 0x21000000 0x140000
```

`nand info` should say page size 2048, OOB 128 and erase size 131072. The dump takes about 10 minutes. **Don't press a key until `MTK #` is back**, and run nothing between the two lines, because `md.b` prints whatever is in memory. If it says *skipping bad block*, the data after that block has moved, so stop.

Turn the log into a file on the PC, with the checksum that `crc32` printed:

```sh
python tools/flashcheck.py decode uboot.log first.bin --size 0x140000 --crc XXXXXXXX
```

It must end with *CRC matches U-Boot*. To check files copied from Linux in two passes (`mtd0a.bin`, `mtd0b.bin` and so on), use `python tools/flashcheck.py check FOLDER`.

If you copy by hand from Linux: remount `/data` and `/system` read-only first, or mtd8 changes while you read it. Read from the `/dev/mtd/mtdNro` devices. Wait for `umount` to finish before you pull the stick out.

## Repair

**Writing the `.bin` files of a backup back to the flash has never been tried.** The restore stick, which works, puts files back and needs a speaker that starts. What is known:

| Part | State |
| --- | --- |
| Backups match the flash | Shown, with repeated reads and U-Boot's checksums |
| U-Boot reads a FAT32 stick (`usb start`, `fatls`, `fatload usb 0:1`) | Shown on one speaker: a 3.25 MiB file had the right checksum |
| U-Boot erases and writes flash | The commands exist. Never run |
| Writing UBI back | Never run, with a known risk, see below |
| Repair without U-Boot | Needs a chip programmer. Never tried |

**The speaker starts, but the software misbehaves.** Don't write to the flash. Use the uninstall or the restore stick.

**Linux doesn't start, but `MTK #` works.** Find out first what is damaged. This only reads:

```
nand read 0x21000000 0x540000 0x340000; crc32 0x21000000 0x340000
```

With firmware 1.5.5 the kernel's checksum is `b3f0c52b`. If you get that, the kernel is fine and the problem is probably in UBI. If not, load your own backup's kernel from the stick:

```
usb start
fatload usb 0:1 0x21000000 speaker-backups/a1b2c3/mtd5.bin
crc32 0x21000000 0x340000
```

Only if that prints `b3f0c52b`, these two **erase and write the flash**. Don't cut the power between them:

```
nand erase 0x540000 0x340000
nand write 0x21000000 0x540000 0x340000
```

Read it again with the first command before you restart.

**UBI is damaged.** There is no tested way. Prefer to unpack the volumes from `mtd8.bin` on a PC and write only the damaged one with `ubi write`. Writing the whole partition with `nand write` may also program empty pages, because this U-Boot has no `nand write.trimffs`. That is a [known problem for UBI](https://lists.infradead.org/pipermail/linux-mtd/2011-June/035801.html) and can cause read errors much later.

**Always use the files of the same speaker.** ENV and UBI must never be swapped between two.

If you do repair one, please [tell how it went](../../../issues). It would help everyone after you.
