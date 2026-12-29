# Restore: puts /data and /system/etc back as they are in a backup of this same speaker. Read by
# stick.sh, after backup.sh, whose functions it uses. Only files are written: never raw flash, the
# bootloader, the kernel or /system. Light: yellow blinking = working, green and blue in turn = done,
# fast red blinking = failed.
ORDER="stereo-restore.txt" # names the backups to put back; a name is taken out when it is done
NOTHING="Nothing was changed"

rs_names() { sed -e 's/\r//g' "$1" 2>/dev/null | sed -n 's/^ *RESTORE *=//p' | tail -n 1 | sed -e 's/[,;]/ /g' -e 'y/ABCDEF/abcdef/'; }

rs_fail() { bk_fail "$1. $NOTHING"; }

rs_mark_done() { # take the name out of the order, so that it doesn't happen again
  bk_mount rw || return 1
  LIST=
  for n in $(rs_names "$RUN/mnt/$SUB/$ORDER"); do [ "$n" = "$NAME" ] || LIST="$LIST $n"; done
  sed "s/^ *RESTORE *=.*/RESTORE=${LIST# }/" "$RUN/mnt/$SUB/$ORDER" > $RUN/order && [ -s $RUN/order ] &&
    cp $RUN/order "$RUN/mnt/$SUB/$ORDER" && echo "$ID" >> "$RUN/mnt/$SUB/stereo/restored.txt" && report "$RUN/mnt/$SUB"
  R=$?
  bk_umount && return $R
}

do_restore() {
  SUB=${STICK#/mnt/usb}; SUB=${SUB#/}
  NAME=
  for n in $(rs_names "$STICK/$ORDER"); do
    case $n in
      $ID|$ID-[0-9]|$ID-[0-9][0-9]) [ -z "$NAME" ] || [ "$NAME" = "$n" ] || NAME=two; [ "$NAME" = two ] || NAME=$n ;;
    esac
  done
  if [ -z "$NAME" ] && grep -q "^$ID" "$STICK/stereo/restored.txt" 2>/dev/null; then
    # done already, and the stick was left in: start as if it wasn't there
    say "this speaker's restore is done and nothing new was ordered"
    release
    [ -x /data/stereo/boot.sh ] && [ -e $HOOK ] && exec sh /data/stereo/boot.sh nostick
    exit 0
  fi
  cp "$STICK/stereo/puttree" $RUN/puttree && chmod 700 $RUN/puttree || end_fail "puttree is missing on the stick. $NOTHING"
  release
  light 1000000 110 000
  wait_player
  [ -n "$NAME" ] || rs_fail "$ORDER doesn't name a backup of this speaker. The names are those of the folders in speaker-backups"
  [ "$NAME" != two ] || rs_fail "$ORDER names two backups of this speaker"
  WHY=$(supported) || rs_fail "not supported: $WHY"

  # Everything is copied to memory and checked before the speaker is touched
  bk_mount ro || rs_fail "$WHY"
  D="$BK/$NAME"
  for f in data.tar etc.tar checksums.txt about.txt; do [ -s "$D/$f" ] || rs_fail "speaker-backups/$NAME is missing or not complete"; done
  grep -q "^Backup of speaker $ID," "$D/about.txt" || rs_fail "the backup is from another speaker"
  grep -qF "$(uname -v)" "$D/about.txt" || rs_fail "the backup is from another firmware version"
  KB=$((($(wc -c < "$D/data.tar") + $(wc -c < "$D/etc.tar")) / 512 + 8192))
  FREE=$(sed -n 's/^MemAvailable: *\([0-9]*\).*/\1/p' /proc/meminfo)
  [ "$(free_kb /tmp)" -gt $KB ] && [ "${FREE:-0}" -gt $KB ] || rs_fail "the backup is too big for the speaker's memory"
  mkdir -p $RUN/want
  for x in data etc; do
    cp "$D/$x.tar" $RUN/$x.tar || rs_fail "cannot read $x.tar"
    A=$(sha512sum < $RUN/$x.tar | cut -d' ' -f1)
    [ ${#A} -eq 128 ] && grep -q "^$A  $x.tar" "$D/checksums.txt" || rs_fail "$x.tar is damaged"
    mkdir -p $RUN/want/$x $RUN/flash-$x
    tar xpf $RUN/$x.tar -C $RUN/want/$x || rs_fail "cannot unpack $x.tar"
    : > $RUN/$x.tar
  done
  bk_umount || rs_fail "$WHY"
  for f in etc/init.d/rcS etc/init.d/S10factorymode etc/passwd etc/profile; do
    [ -s $RUN/want/$f ] || rs_fail "the backup has no $f"
  done
  mount -o bind /data $RUN/flash-data && mount -o bind /system/etc $RUN/flash-etc || rs_fail "cannot look at the speaker's folders"
  ram_states
  sleep 10 # the stock software writes a few files while it starts
  say "putting back $NAME"

  NOTHING="Part of it may be done. Start the speaker with this stick again to finish"
  # First the start file of the stereo software: from here on, the speaker starts as stock even if
  # the power goes. If the backup has that file, it comes back after everything it needs.
  rm -f $HOOK; sync
  for x in data etc; do
    $RUN/puttree fill $RUN/want/$x $RUN/flash-$x || rs_fail "could not write all files of $x"
    $RUN/puttree prune $RUN/want/$x $RUN/flash-$x || rs_fail "could not remove all new files of $x"
    sync
  done
  # Nothing may change these files again before the restart, and the check should read the flash
  mount -o remount,ro /data 2>/dev/null
  echo 3 > /proc/sys/vm/drop_caches
  for x in data etc; do
    $RUN/puttree check $RUN/want/$x $RUN/flash-$x || rs_fail "$x is not as in the backup"
  done
  say "all files are as in the backup"
  RESULT=RESTORED
  rs_mark_done || say "the stick was gone, so the order stays on it: $WHY"
  light 1000000 010 001
  signal ok
}
