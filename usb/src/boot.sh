#!/bin/sh
# Installed version: starts the stereo software after power-on. It runs in the background and
# after the stock software, so whatever goes wrong here, the speaker still boots as before.
# In /data/stereo:
#   active       folder name of the version in use
#   role         leader or follower, for the first start
#   ap-password  password of the speakers' own Wi-Fi network, for the first start
#   ap-name      name of that network, for the first start
#   tries        power-ons in a row that did not last a minute with the software running
. /data/stereo/lib.sh
SOUNDS=/data/stereo
exec >/tmp/stereo-boot.log 2>&1 </dev/null
cd /data/stereo || exit 1

if [ "$1" != nostick ] && [ -n "$(find /mnt/usb -iname usbfactorymode 2>/dev/null)" ]; then
  # A stereo stick is plugged in. It does its work and then starts the software itself.
  i=0
  while [ $i -lt 90 ]; do
    [ -e /tmp/.stereo-stick-active ] && { say "leaving it to the USB stick"; exit 0; }
    sleep 1; i=$((i + 1))
  done
  say "the stick did not start"
fi

wait_player
A=$(cat active 2>/dev/null)
[ -n "$A" ] && [ -x "$A/app/start.sh" ] || { say "nothing installed"; exit 1; }

N=$(cat tries 2>/dev/null)
case "$N" in [0-9]) ;; *) N=0 ;; esac
if [ "$N" -ge 3 ]; then
  say "three power-ons in a row ended early, so this one stays stock"
  echo 0 > tries; sync
  signal fail
  exit 1
fi
echo $((N + 1)) > tries; sync

if run_app "/data/stereo/$A/app" /data/stereo/config "$(cat role)" "$(cat ap-password)" "$(cat ap-name 2>/dev/null)"; then
  sleep 60
  echo 0 > tries; sync
else
  echo 0 > tries; sync
  stop_app "/data/stereo/$A/app"
  signal fail
fi
