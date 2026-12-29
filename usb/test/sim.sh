#!/bin/bash
# Simulated speaker. Runs the real stock start script, which can't be published, and
# the real stick files with BusyBox and only the commands the speaker has. Sound, Wi-Fi and the
# stereo programs are stand-ins. Flash is a folder and the stick a disk image (ext4,
# because this PC's kernel has no FAT), and both survive a "power-on".
# That script is $STOCK, see stock.sh.
#   sim.sh new               fresh speaker in $R
#   sim.sh stick FOLDER      make the stick from a folder; sim.sh look  copies it to $STICK.d
#   sim.sh boot SECONDS      power on, wait, power off (KILL_AT=pattern: cut power at that log line)
R=${R:-/tmp/spk}; STICK=${STICK:-/tmp/stick.img}
HERE=$(cd "$(dirname "$0")"; pwd)
APPLETS=$(cat "$HERE/busybox-commands.txt")
. "$HERE/stock.sh"
case $R in /tmp/?*) ;; *) echo "R must be under /tmp"; exit 1 ;; esac
case $1 in
new)
  [ -d "$R" ] && mv "$R" "$(mktemp -d)/"; mkdir -p $R/{bin,proc,dev/block,tmp,mnt/usb,data,etc,run,host,sys/bus/i2c/devices/2-0030,sys/class/net/wlan0}
  mkdir -p $R/system/{bin,etc/init.d,vendor/bin,usr/app/source_mngr/resource,usr/app/ws_speaker}
  rmdir $R/etc; ln -s /system/etc $R/etc
  cp /usr/bin/busybox $R/bin/busybox
  # the shell is dash: Ubuntu's BusyBox shell would skip the stand-ins below and use its own commands
  mkdir -p $R/lib/x86_64-linux-gnu $R/lib64; cp -L /lib/x86_64-linux-gnu/libc.so.6 $R/lib/x86_64-linux-gnu/; cp -L /lib64/ld-linux-x86-64.so.2 $R/lib64/
  for a in $APPLETS; do [ $a != busybox ] && busybox --list | grep -qxF -- "$a" && ln -sf busybox "$R/bin/$a"; done
  echo ad82584f > $R/sys/bus/i2c/devices/2-0030/name; echo "${MAC:-02:00:00:a1:b2:c3}" > $R/sys/class/net/wlan0/address
  printf 'speakermodel = Sharp\n' > $R/system/usr/app/source_mngr/resource/source_mngr_config.ini
  echo speakertype=LS > $R/system/etc/ws_spk_cfg.ini
  head -c 172740 /dev/zero > $R/system/vendor/bin/a2dp_player.bin
  for s in a2dp p2p; do echo IDLE > $R/system/etc/init.d/${s}_state; done; echo MUTE > $R/system/etc/init.d/amp_state
  cp "$STOCK" $R/system/etc/init.d/S10factorymode
  chmod 755 $R/system/etc/init.d/S10factorymode
  mkdir -p $R/dev/mtd $R/sys/class/pwm/pwmchip0/pwm{13,14,15} # nine small partitions and the light
  for n in 0 1 2 3 4 5 6 7 8; do
    z=$((n == 8 ? 3000000 : 131072 * (n + 1))); mkdir -p $R/sys/class/mtd/mtd$n; echo $z > $R/sys/class/mtd/mtd$n/size
    head -c $z /dev/urandom > $R/dev/mtd/mtd${n}ro; done
  cp --remove-destination $HERE/shims/* $R/bin/; cp --remove-destination /usr/bin/dash $R/bin/sh; cp --remove-destination /usr/bin/setsid $R/bin/setsid; chmod 755 $R/bin/*
  ;;
stick) chmod -R 755 "$2"; rm -f $STICK; truncate -s ${STICKMB:-24}M $STICK; mkfs.ext4 -q -d "$2" $STICK ;;
look) rm -rf ${STICK:?}.d; mkdir $STICK.d; debugfs -R "rdump / $STICK.d" $STICK 2>/dev/null ;;
boot)
  mkdir -p $R/tmp $R/mnt/usb; rm -f $R/dev/block/sd[ab]1
  if [ -z "$NOSTICK" ]; then e2fsck -fy $STICK >/dev/null 2>&1; L=$(losetup -f --show $STICK); mknod $R/dev/block/sda1 b 7 ${L#/dev/loop}; fi
  timeout -k 1 $(( $2 + 30 )) unshare -mpfn --kill-child bash -c '
    R=$1; mount --make-rprivate /; mount -t proc p $R/proc; mount -t tmpfs t $R/tmp; mount -t tmpfs t $R/mnt/usb
    mount --bind $R/data $R/data; mount --bind $R/system/etc $R/system/etc
    for d in null urandom zero; do touch $R/dev/$d; mount --bind /dev/$d $R/dev/$d; done
    /usr/bin/busybox ifconfig lo up
    exec chroot $R /bin/busybox env -i CUT=$CUT PATH=/bin:/system/vendor/bin PLAYER=$PLAYER /bin/sh /bin/fake-rcS' _ $R > $R/console.log 2>&1 &
  P=$!; i=0
  while [ $i -lt $(( $2 * 5 )) ]; do sleep .2; i=$((i+1)); if [ -n "$KILL_AT" ] && grep -q "$KILL_AT" $R/host/trace $R/host/events 2>/dev/null; then break; fi; done
  pkill -9 -P $(pgrep -P $P | head -1) 2>/dev/null; kill -9 $(pgrep -P $P) $P 2>/dev/null; wait $P 2>/dev/null
  [ -z "$L" ] || { sleep .3; losetup -d $L; }
  ;;
esac
