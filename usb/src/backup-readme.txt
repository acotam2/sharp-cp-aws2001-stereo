BACKUP OF ONE SPEAKER

KEEP THIS FOLDER PRIVATE. It can hold Wi-Fi passwords and Bluetooth pairing keys, and it holds
the manufacturer's software, which you may not publish.
Copy it to a second place, such as your PC. It belongs to this one speaker only: the last part
of the folder name is the end of the speaker's Wi-Fi address.

  mtd0.bin to mtd8.bin  the flash as Linux sees it, one file for each partition
  data.tar              the files in /data, where the stereo software is installed
  etc.tar               the files in /system/etc, where its start file goes
  checksums.txt         SHA-512 of all these files. They matched the speaker when this was made
  about.txt             the speaker's versions and what happened during the backup

Not included: the first 1.25 MiB of the flash. Linux can't read it. It is needed to start the
speaker, and neither this backup nor the stereo software touches it.

What it is good for:
- To take the stereo software off again you don't need this backup. Use the uninstall stick.
- data.tar and etc.tar can put single files back, for example a settings file.
- The .bin files are for a speaker that no longer starts. Writing them back needs the serial port
  and has never been tried. mtd8.bin can't simply be written back as it is.
