#!/bin/sh
# Stops this speaker's part of the stereo pair and gives sound, button and LED back to the stock
# software. Wi-Fi stays disconnected until a reboot.
case "$0" in */*) cd "${0%/*}" || exit 1 ;; esac
export RUN=${RUN:-/tmp/stereo-run}
rm -f "$RUN/on"
killall speakerd 2>/dev/null && {
  i=0
  while [ $i -lt 8 ] && pidof speakerd >/dev/null; do sleep 1; i=$((i + 1)); done
  killall -9 speakerd 2>/dev/null
}
./speakerd bluetooth-on # in case speakerd could not do it itself
killall shairport-sync 2>/dev/null
killall stereod 2>/dev/null
[ -f "$RUN/hostapd.pid" ] || [ -f "$RUN/net_id" ] && sh net.sh down >/dev/null 2>&1
umount /system/usr/app/ws_speaker/asound.conf 2>/dev/null
umount /system/etc/alsa.conf 2>/dev/null
[ "$1" = quiet ] || echo "stopped"
exit 0
