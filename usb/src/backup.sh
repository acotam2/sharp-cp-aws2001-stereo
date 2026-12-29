# Backup: copies the whole flash to the stick and proves the copy. Read by stick.sh.
# No file on the speaker is changed and nothing is deleted, on the speaker or on the stick. Light:
# slow white blinking = copying, steady green = done and safe to pull out, fast red blinking = failed.
PWM=/sys/class/pwm/pwmchip0

light() { # $1 pause, then colours as red-green-blue bits, repeated until the next call
  [ -z "$LIGHT" ] || kill $LIGHT 2>/dev/null
  (
    P=$1; shift
    while :; do
      for c in "$@"; do
        for n in 13 14 15; do
          case $c in 1*) v=5000 ;; *) v=0 ;; esac
          echo $v > $PWM/pwm$n/duty_cycle
          c=${c#?}
        done 2>/dev/null
        usleep $P
      done
    done
  ) &
  LIGHT=$!
}

bk_mount() { # ro | rw. Finds the stick again even if it dropped off and came back as another device
  for d in /dev/block/sd?1; do
    [ -e $d ] && mount -t vfat -o $1 $d $RUN/mnt 2>/dev/null || continue
    if grep -q "^$MODE" "$RUN/mnt/$SUB/stereo/mode.txt" 2>/dev/null; then
      BK="$RUN/mnt/$SUB/speaker-backups"; W="$BK/$ID-unfinished"
      return 0
    fi
    umount $RUN/mnt
  done
  WHY="the stick cannot be found any more"
  return 1
}

bk_umount() { # only when this has worked is everything really on the stick
  sync
  i=0
  while grep -q " $RUN/mnt " /proc/mounts; do
    umount $RUN/mnt 2>/dev/null && continue
    i=$((i + 1)); [ $i -lt 15 ] || { WHY="the stick cannot be released"; return 1; }
    sleep 1
  done
}

bk_read() { # one item straight from the speaker: mtd0 to mtd8, data or etc
  case $1 in
    mtd*) dd if=/dev/mtd/${1}ro bs=131072 2>/dev/null ;;
    *) $RUN/savetree $RUN/flash-$1 2>$RUN/savetree-$1.log ;;
  esac
}
bk_file() { case $1 in mtd*) echo $1.bin ;; *) echo $1.tar ;; esac; }

bk_copy() { # copy the items in TODO, then compare each with a fresh read of the flash
  bk_mount rw || return 1
  mkdir -p "$W"
  for x in $TODO; do
    if ! bk_read $x > "$W/$(bk_file $x)"; then WHY="copying $x failed"; bk_umount; return 1; fi
  done
  bk_umount && bk_mount ro || return 1 # now the files can only come from the stick, not from memory
  LEFT=
  for x in $TODO; do
    F=$(bk_file $x)
    A=$(sha512sum < "$W/$F" | cut -d' ' -f1); B=$(bk_read $x | sha512sum | cut -d' ' -f1)
    if [ ${#A} -eq 128 ] && [ "$A" = "$B" ]; then
      echo "$A  $F" >> $RUN/checksums; say "$x is on the stick and matches the speaker"
    else LEFT="$LEFT $x"; say "$x does not match"; fi
  done
  TODO=$LEFT
  bk_umount || return 1
  WHY="the copy of$TODO does not match the speaker"
  [ -z "$TODO" ]
}

bk_info() {
  echo "Backup of speaker $ID, made while it was running"
  echo; echo "Stereo software installed: $(cat /data/stereo/active 2>/dev/null || echo no)"
  uname -a; cat /sys/firmware/devicetree/base/model 2>/dev/null; echo
  fw_printenv sw_ver hw_rev 2>/dev/null
  echo; cat /proc/mtd
  echo; grep . /sys/class/mtd/mtd*/bad_blocks /sys/class/mtd/mtd*/ecc_failures 2>/dev/null
  echo; cat $RUN/savetree-*.log 2>/dev/null
  echo; cat /tmp/stereo-stick.log
}

bk_unlock() { mount -o remount,rw /data; mount -o remount,rw /system; } 2>/dev/null

bk_fail() {
  say "$1"
  bk_unlock
  bk_umount
  if bk_mount rw; then report "$RUN/mnt/$SUB"; bk_umount; fi
  light 200000 100 000
  signal fail
  exit 1
}

do_backup() {
  SUB=${STICK#/mnt/usb}; SUB=${SUB#/}
  cp "$STICK/stereo/savetree" $RUN/savetree && chmod 700 $RUN/savetree || end_fail "savetree is missing on the stick"
  cp "$STICK/stereo/backup-readme.txt" $RUN/
  release
  light 1000000 111 000
  wait_player
  # the folders as they are in flash, without the copies in memory that ram_states puts over them
  for x in data etc; do mkdir -p $RUN/flash-$x; done
  mount -o bind /data $RUN/flash-data && mount -o bind /system/etc $RUN/flash-etc || bk_fail "cannot look at the speaker's folders"
  ram_states
  sleep 10 # the stock software writes a few files while it starts
  # Keep the flash still. /system/etc is always in use and refuses, but nobody writes there now.
  sync; mount -o remount,ro /data; mount -o remount,ro /system

  [ -e /dev/mtd/mtd0ro ] || bk_fail "the flash cannot be read"
  bk_mount rw || bk_fail "$WHY"
  TODO=; NEED=65536
  for d in /dev/mtd/mtd[0-9]*ro; do
    x=${d#/dev/mtd/}; x=${x%ro}; TODO="$TODO $x"
    NEED=$((NEED + $(cat /sys/class/mtd/$x/size) / 1024))
    # an interrupted backup of this speaker left this behind: it is written again, so free its space
    [ ! -s "$W/$x.bin" ] || : > "$W/$x.bin"
  done
  sync
  FREE=$(free_kb $RUN/mnt)
  bk_umount || bk_fail "$WHY"
  [ "$FREE" -gt $NEED ] || bk_fail "the stick needs $((NEED / 1024)) MB of free space and has $((FREE / 1024)) MB"
  TODO="$TODO data etc"
  : > $RUN/checksums
  t=1
  until bk_copy; do
    say "try $t: $WHY"
    bk_umount || bk_fail "$WHY"
    [ $t -lt 4 ] || bk_fail "gave up: $WHY"
    t=$((t + 1)); sleep 5
  done

  bk_mount rw || bk_fail "$WHY"
  N=$ID; i=2
  while [ -e "$BK/$N" ]; do N=$ID-$i; i=$((i + 1)); done # never touch an earlier backup
  say "complete: speaker-backups/$N"
  bk_info > "$W/about.txt" && cp $RUN/backup-readme.txt "$W/READ-ME.txt" && cp $RUN/checksums "$W/checksums.txt" &&
    sync && mv "$W" "$BK/$N" || bk_fail "cannot finish the backup on the stick"
  bk_umount && bk_mount ro || bk_fail "$WHY"
  cmp -s "$BK/$N/checksums.txt" $RUN/checksums || bk_fail "the finished backup cannot be read back"
  bk_umount || bk_fail "$WHY"
  bk_unlock
  light 1000000 010
  signal ok
}
