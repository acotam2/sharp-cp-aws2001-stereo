#!/bin/sh
# Prepares the sound for speakerd:  audio.sh leader|follower
# Exit 0 = ready, 3 = ready except that Bluetooth can't be passed to both speakers, other = failed.
# Undone by a reboot. Needs RUN, a folder in memory.
case "$0" in */*) cd "${0%/*}" || exit 1 ;; esac
RUN=${RUN:-/tmp/stereo-run}
STATE=${STATE:-/etc/init.d/a2dp_state}
AMP=${AMP:-/etc/init.d/amp_state}
READY=$RUN/amp-ready

# --- Once after power-on, let the stock software load its tuning and limiter into the amplifier,
# by telling it for a few seconds that Bluetooth is connected.
if [ ! -f "$READY" ]; then
  i=0 # right after power-on the stock software may still be starting
  while [ $i -lt 40 ] && ! { [ -f "$STATE" ] && pidof ui_manager.bin >/dev/null; }; do sleep 1; i=$((i + 1)); done
  if grep -q CONNECTED "$STATE"; then
    echo "amplifier: a phone is connected, so the tuning is already loaded"
  else
    # when stop.sh ends this script halfway, put the stock software back first
    trap 'echo IDLE > "$STATE"; exit 1' TERM INT
    echo CONNECTED > "$STATE"
    i=0
    while [ $i -lt 15 ] && ! grep -q UNMUTE "$AMP"; do sleep 1; i=$((i + 1)); done
    grep -q UNMUTE "$AMP"; bad=$?
    [ $bad = 0 ] && sleep 1
    echo IDLE > "$STATE"
    sleep 2
    trap - TERM INT
    [ $bad = 0 ] || { echo "amplifier: the tuning did not load"; exit 1; }
    echo "amplifier: tuning loaded after $i s"
  fi
  touch "$READY"
fi
[ "$1" = leader ] || exit 0

# --- Send what the stock Bluetooth player plays into a loopback sound card instead of the amplifier
A=${ASOUND:-/system/usr/app/ws_speaker/asound.conf}
C=/system/etc/alsa.conf
if [ ! -d /proc/asound/Loopback ]; then
  insmod /system/lib/modules/snd-aloop.ko pcm_substreams=2
  sleep 1
  [ -d /proc/asound/Loopback ] || { echo "no loopback card"; exit 3; }
fi
grep -q '^pcm\.mtkhw_direct{' "$A" && exit 0
grep -q '^pcm\.mtkhw{' "$A" || { echo "asound.conf is not what this script expects"; exit 3; }
sed -e 's/^pcm\.mtkhw{/pcm.mtkhw_direct{/' -e 's/slave\.pcm "mtkhw"/slave.pcm "mtkhw_direct"/' "$A" > "$RUN/asound.conf"
cat >> "$RUN/asound.conf" <<'EOF'

pcm.mtkhw {
  type plug
  slave {
    pcm { type hw card Loopback device 0 subdevice 0 }
    format S16_LE
    rate 48000
    channels 2
  }
}
EOF
cat $C > "$RUN/alsa.conf"
mount -o bind "$RUN/asound.conf" "$A" || exit 3
# a changed alsa.conf makes running programs read their sound settings again
mount -o bind "$RUN/alsa.conf" $C || { umount "$A"; exit 3; }
echo "Bluetooth goes to both speakers"
