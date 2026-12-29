#!/bin/sh
# Runs from memory. $1 is the stick's folder. Does what stereo/mode.txt says:
# portable, install, uninstall, backup or restore.
STICK=$1
RUN=/tmp/stereo-stick
SOUNDS=$RUN
. $RUN/lib.sh
ID=$(speaker_id)
MODE=$(sed 's/\r//g' "$STICK/stereo/mode.txt" 2>/dev/null)
RESULT=FAILED
SETTINGS="$STICK/stereo-settings.txt"

setting() { sed -e 's/\r//g' "$SETTINGS" 2>/dev/null | sed -n "s/^ *$1 *= *\([A-Za-z0-9]*\).*/\1/p" | tail -n 1; }

# Reports may be shared: no names, passwords or addresses. The speaker's ID is part of its address
clean() {
  for w in "$NAME" "$PASS"; do case "$w" in ''|*[!A-Za-z0-9-]*) ;; *) echo "s/$w/[private]/g" ;; esac; done > $RUN/clean.sed
  { [ -z "$ID" ] || echo "s/$ID/[speaker]/g"
    echo 's/[0-9a-fA-F][0-9a-fA-F]\(:[0-9a-fA-F][0-9a-fA-F]\)\{5\}/[address]/g'; echo 's/[0-9a-fA-F]\{64\}/[key]/g'; } >> $RUN/clean.sed
  sed -f $RUN/clean.sed
}

report() { # $1 stick. The result and what is needed to find a fault
  WHO=$(sed -n "s/^$ID \([a-z]*\).*/-\1/p" "$1/stereo/speakers.txt" 2>/dev/null | tail -n 1) # -leader or -follower
  { echo "$RESULT: $MODE"
    echo; cat /tmp/stereo-stick.log
    echo; echo "--- start.sh"; tail -n 40 /tmp/stereo-start.log 2>/dev/null
    echo; echo "--- speaker"; uname -a; cat /sys/firmware/devicetree/base/model 2>/dev/null; echo
    fw_printenv sw_ver hw_rev 2>/dev/null
    free; df; ls -la /data /data/stereo $SD 2>/dev/null
  } 2>&1 | clean > "$1/stereo-report$WHO.txt" 2>/dev/null
  sync
}

# The stock software mounted the stick. Let go of it, so that it can be pulled out.
release() {
  M=$(sed -n 's/^\/dev\/block\/sd[a-z]1 \([^ ]*\) .*/\1/p' /proc/mounts | tail -n 1)
  [ -n "$M" ] || return 0
  sync
  umount "$M" 2>/dev/null || { mount -o remount,ro "$M"; umount -l "$M"; }
}

with_stick() { # mount this stick again for a moment and run a command with its folder
  for d in /dev/block/sd?1; do # not always sda1: a stick can drop off and come back
    [ -e $d ] && mount -t vfat $d $RUN/mnt 2>/dev/null || continue
    if grep -q "^$ID " "$RUN/mnt/$SUB/stereo/speakers.txt" 2>/dev/null; then
      "$@" "$RUN/mnt/$SUB"; R=$?
      sync; umount $RUN/mnt
      return $R
    fi
    umount $RUN/mnt
  done
  return 1
}

end_fail() {
  say "$1"
  report "$STICK"
  release
  signal fail
  # a failed update leaves the old version in place, so use that
  [ -x /data/stereo/boot.sh ] && [ -e $HOOK ] && exec sh /data/stereo/boot.sh nostick
  exit 1
}

pick_role() {
  F="$STICK/stereo/speakers.txt"
  ROLE=$(setting ROLE)
  case "$ROLE" in
    leader|follower) ;;
    *)
      ROLE=$(sed -n "s/^$ID //p" "$F" 2>/dev/null | tail -n 1)
      if [ -z "$ROLE" ]; then
        if ! grep -q ' leader$' "$F" 2>/dev/null; then ROLE=leader
        elif ! grep -q ' follower$' "$F"; then ROLE=follower
        else end_fail "this stick already knows two other speakers. Delete stereo/speakers.txt on it to start over"
        fi
      fi ;;
  esac
  { grep -v "^$ID " "$F" 2>/dev/null; echo "$ID $ROLE"; } > $RUN/speakers
  if ! cmp -s $RUN/speakers "$F"; then
    cp $RUN/speakers "$F" && sync || end_fail "cannot write to the stick"
  fi
  say "speaker $ID is the $ROLE"
}

pick_name() { # one Wi-Fi name for both speakers, made up on first use and shown in stereo-settings.txt
  NAME=$(sed -e 's/\r//g' "$SETTINGS" 2>/dev/null | sed -n 's/^ *WIFI_NAME *= *//p' | tail -n 1 | sed 's/ *$//')
  if [ -z "$NAME" ]; then
    # a second copy, as for the password below
    NAME=$(sed 's/[^A-Za-z0-9-].*//' "$STICK/stereo/wifi-name.txt" 2>/dev/null)
    # the name this speaker got when it was installed, perhaps from another stick
    [ -n "$NAME" ] || NAME=$(cat /data/stereo/ap-name 2>/dev/null)
    if [ -z "$NAME" ]; then
      # Pairs from before names were made up keep theirs. With a fixed role there may be a second
      # stick, which can't know what this one would make up.
      if [ -s "$STICK/stereo/wifi-password.txt" ] || [ -s /data/stereo/active ]; then NAME=SharpStereo
      else case "$(setting ROLE)" in
        leader|follower) NAME=SharpStereo ;;
        *) # no vowels, so no words, and nothing that looks like something else
          for n in $(hexdump -n 4 -e '4/1 "%02x "' /dev/urandom); do
            NAME=$NAME$(echo BCDFGHJKLMNPQRSTVWXZ23456789 | cut -c$((0x$n % 28 + 1)))
          done
          [ ${#NAME} -eq 4 ] || end_fail "could not make up a name"
          NAME=SharpStereo-$NAME ;;
      esac; fi
    fi
    if grep -q '^WIFI_NAME=' "$SETTINGS" 2>/dev/null; then sed "s/^WIFI_NAME=.*/WIFI_NAME=$NAME/" "$SETTINGS" > $RUN/settings
    else { cat "$SETTINGS"; echo; echo "WIFI_NAME=$NAME"; } > $RUN/settings; fi # a settings file from an older package
    grep -q "^WIFI_NAME=$NAME" $RUN/settings &&
      cp $RUN/settings "$SETTINGS" && sync || end_fail "cannot write stereo-settings.txt"
  fi
  case "$NAME" in *[!A-Za-z0-9-]*) end_fail "WIFI_NAME can only have letters, digits and -" ;; esac
  [ ${#NAME} -le 32 ] || end_fail "WIFI_NAME can have at most 32 letters"
  [ "$(cat "$STICK/stereo/wifi-name.txt" 2>/dev/null)" = "$NAME" ] || { echo "$NAME" > "$STICK/stereo/wifi-name.txt"; sync; }
}

pick_password() { # one for both speakers, made up on first use and shown in stereo-settings.txt
  PASS=$(setting WIFI_PASSWORD)
  if [ -z "$PASS" ]; then
    # a second copy, because unpacking a newer package replaces stereo-settings.txt
    PASS=$(sed 's/[^A-Za-z0-9].*//' "$STICK/stereo/wifi-password.txt" 2>/dev/null)
    # the one this speaker got when it was installed, perhaps from another stick
    [ -n "$PASS" ] || PASS=$(sed 's/[^A-Za-z0-9].*//' /data/stereo/ap-password 2>/dev/null)
    [ -n "$PASS" ] || PASS=$(hexdump -n 6 -e '6/1 "%02x"' /dev/urandom)
    sed "s/^WIFI_PASSWORD=.*/WIFI_PASSWORD=$PASS/" "$SETTINGS" > $RUN/settings &&
      grep -q "^WIFI_PASSWORD=$PASS" $RUN/settings &&
      cp $RUN/settings "$SETTINGS" && sync || end_fail "cannot write stereo-settings.txt"
  fi
  [ ${#PASS} -ge 8 ] && [ ${#PASS} -le 63 ] || end_fail "WIFI_PASSWORD needs 8 to 63 letters and digits"
  [ "$(cat "$STICK/stereo/wifi-password.txt" 2>/dev/null)" = "$PASS" ] || { echo "$PASS" > "$STICK/stereo/wifi-password.txt"; sync; }
}

check_payload() { # copy to memory first, then check the copy
  WANT=$(sed 's/[^0-9a-f].*//' "$STICK/stereo/app.sha512" 2>/dev/null)
  [ ${#WANT} -eq 128 ] || end_fail "app.sha512 is missing on the stick"
  cp "$STICK/stereo/app.tar" $RUN/app.tar || end_fail "cannot read app.tar"
  SUM=$(sha512sum < $RUN/app.tar | sed 's/ .*//')
  [ "$SUM" = "$WANT" ] || end_fail "app.tar is damaged. Copy the files to the stick again"
  REL=v-$(echo "$SUM" | cut -c1-12)
}

unpack() { # $1 new folder
  mkdir -p "$1" && tar xf $RUN/app.tar -C "$1" || return 1
  sync
  ( cd "$1" && while read -r H F; do
      [ "$(sha512sum < "$F" | sed 's/ .*//')" = "$H" ] || exit 1
    done < files.sha512 ) && [ -x "$1/app/start.sh" ]
}

put() { # $1 source, $2 target, $3 permissions: the target is either the old file or the whole new one
  T=${2%/*}/.new-stereo
  cp "$1" "$T" && chmod "$3" "$T" && sync && cmp -s "$1" "$T" && mv "$T" "$2" && sync
}

put_text() { echo "$2" > $RUN/text; put $RUN/text "/data/stereo/$1" "${3:-644}"; }

free_kb() { df -k "$1" | tail -n 1 | awk '{print $(NF-2)}'; }

finger() { ( cd /tmp/stereo-config && ls -A && cat ./* 2>/dev/null ) | md5sum; }

save() { # $1 stick
  D="$1/stereo/saved/$ID"
  mkdir -p "$1/stereo/saved"
  rm -rf "${D:?}.new"
  cp -r /tmp/stereo-config "$D.new" && sync || return 1
  if [ -d "$D" ]; then rm -rf "${D:?}.old"; mv "$D" "$D.old"; fi
  mv "$D.new" "$D" && sync && rm -rf "${D:?}.old"
}

do_portable() {
  pick_role
  pick_name
  pick_password
  check_payload
  unpack /tmp/stereo-app || end_fail "could not unpack into memory"
  rm -f /tmp/stereo-stick/app.tar
  C=/tmp/stereo-config; O="$STICK/stereo/saved/$ID"
  # .old is there alone only if the power went during a save
  if [ -d "$O" ]; then cp -r "$O" $C; elif [ -d "$O.old" ]; then cp -r "$O.old" $C; fi
  mkdir -p $C
  SAVED=$(finger)
  RESULT=STARTED; report "$STICK"
  SUB=${STICK#/mnt/usb}; SUB=${SUB#/}
  release
  wait_player
  signal ok
  if ! run_app /tmp/stereo-app/app $C "$ROLE" "$PASS" "$NAME"; then
    stop_app /tmp/stereo-app/app
    RESULT=FAILED; with_stick report
    signal fail
    exit 1
  fi
  # copy changed settings back to the stick, once they have been still for a few seconds
  LAST=$SAVED
  while :; do
    sleep 5
    NOW=$(finger)
    if [ "$NOW" != "$SAVED" ] && [ "$NOW" = "$LAST" ]; then
      with_stick save && { SAVED=$NOW; say "settings saved on the stick"; }
    fi
    LAST=$NOW
  done
}

clean_old() { # keep only the version in use
  for d in /data/stereo/v-*; do [ "$d" = "/data/stereo/$REL" ] || rm -rf "${d:?}"; done
  sync
}

do_install() {
  pick_role
  pick_name
  pick_password
  check_payload
  OLD=$(cat /data/stereo/active 2>/dev/null)
  if [ "$OLD" = "$REL" ] && [ -x "/data/stereo/$REL/app/start.sh" ] && [ -x /data/stereo/boot.sh ] && [ -x $HOOK ]; then
    say "this version is already installed"
    RESULT="ALREADY INSTALLED"
    report "$STICK"; release
    exec sh /data/stereo/boot.sh nostick
  fi
  SIZE=$(($(wc -c < $RUN/app.tar) / 1024))
  [ "$(free_kb /data)" -gt $((SIZE * 2 + 2048)) ] || end_fail "not enough free space in /data"
  [ "$(free_kb /system/etc)" -gt 64 ] || end_fail "not enough free space in /system/etc"
  mkdir -p /data/stereo/config || end_fail "cannot write to /data"

  # Nothing below is used until "active" and the start file name it, so power may fail anywhere
  rm -rf /data/stereo/unpacking
  unpack /data/stereo/unpacking || { rm -rf /data/stereo/unpacking; end_fail "could not unpack into flash"; }
  [ -e "/data/stereo/$REL" ] && rm -rf /data/stereo/"${REL:?}"
  mv /data/stereo/unpacking "/data/stereo/$REL" && sync || end_fail "cannot write to /data"
  put_text role "$ROLE" && put_text ap-password "$PASS" 600 && put_text ap-name "$NAME" || end_fail "cannot write to /data"
  N=/data/stereo/$REL/sys
  for f in lib.sh ok.wav fail.wav; do put "$N/$f" /data/stereo/$f 644 || end_fail "could not install $f"; done
  put "$N/boot.sh" /data/stereo/boot.sh 755 || end_fail "could not install boot.sh"
  put_text active "$REL" || end_fail "could not switch versions"
  put_text tries 0
  put "$N/S95stereo" $HOOK 755 || { rm -f /system/etc/init.d/.new-stereo; end_fail "could not install the start file"; }
  say "installed $REL"

  if [ -n "$OLD" ] && [ "$OLD" != "$REL" ]; then
    # an update must prove itself before the old version goes
    wait_player
    if run_app "/data/stereo/$REL/app" /data/stereo/config "$ROLE" "$PASS" "$NAME"; then
      clean_old
      RESULT=UPDATED; report "$STICK"; release
      exit 0
    fi
    stop_app "/data/stereo/$REL/app"
    if [ -d "/data/stereo/$OLD" ]; then
      put_text active "$OLD"
      rm -rf /data/stereo/"${REL:?}"; sync
      RESULT="FAILED, went back to the previous version"
    fi
    end_fail "the new version did not start"
  fi
  clean_old
  RESULT=INSTALLED; report "$STICK"; release
  wait_player
  signal ok
  exec sh /data/stereo/boot.sh nostick
}

do_uninstall() {
  A=$(cat /data/stereo/active 2>/dev/null)
  rm -f /system/etc/init.d/S95stereo /system/etc/init.d/.new-stereo
  sync
  [ -e $HOOK ] && end_fail "cannot remove the start file"
  [ -n "$A" ] && stop_app "/data/stereo/$A/app"
  rm -rf /data/stereo
  sync
  [ -e /data/stereo ] && end_fail "some files could not be removed"
  say "removed. The speaker is stock again"
  RESULT=REMOVED
  report "$STICK"; release
  wait_player
  signal ok
}

say "stick started, mode $MODE, speaker $ID"
[ -n "$ID" ] || end_fail "the Wi-Fi address cannot be read"
if [ "$MODE" = backup ]; then
  # only reads the speaker, so it may run on any version of it
  cp "$STICK/stereo/backup.sh" $RUN/ && . $RUN/backup.sh || end_fail "backup.sh is missing on the stick"
  do_backup
  exit 0
fi
if [ "$MODE" = restore ]; then
  cp "$STICK/stereo/backup.sh" "$STICK/stereo/restore.sh" $RUN/ && . $RUN/backup.sh && . $RUN/restore.sh || end_fail "restore.sh is missing on the stick"
  do_restore
  exit 0
fi
if [ "$MODE" != uninstall ]; then
  WHY=$(supported) || end_fail "not supported: $WHY. Nothing was changed"
fi
case "$MODE" in
  portable) do_portable ;;
  install) do_install ;;
  uninstall) do_uninstall ;;
  *) end_fail "stereo/mode.txt is missing or wrong" ;;
esac
