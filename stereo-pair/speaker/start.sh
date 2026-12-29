#!/bin/sh
# Starts this speaker's part of the stereo pair. Returns 0 once its web page answers; Wi-Fi and
# sound follow within about a minute and a half. A reboot undoes everything.
# CONFIG_DIR  where the settings are kept (default: the folder "config" next to this file)
# ROLE_DEFAULT  leader or follower, used until a role is saved (default: the speakers sort it out)
# AP_NAME_DEFAULT  name of the speakers' own Wi-Fi for a new pair, such as SharpStereo-4F2K (default:
#   SharpStereo). The AirPlay name and the .local address follow from it
# AP_PASSWORD_DEFAULT  password of the speakers' own Wi-Fi until one is chosen on the page
case "$0" in */*) cd "${0%/*}" || exit 1 ;; esac
DIR=$(pwd)
export RUN=${RUN:-/tmp/stereo-run} CONFIG_DIR=${CONFIG_DIR:-$DIR/config}
ulimit -s 1024
mkdir -p "$RUN" "$CONFIG_DIR" || exit 1
./stop.sh quiet
rm -f "$RUN/port"
touch "$RUN/on"
setsid sh -c 'while [ -f "$RUN/on" ]; do ./speakerd; sleep 2; done' >> "$RUN/speakerd.log" 2>&1 < /dev/null &
i=0
while [ $i -lt 20 ]; do
  sleep 1; i=$((i + 1))
  ./speakerd health && { echo "started"; exit 0; }
done
echo "FAILED: the web page does not answer"
tail -n 20 "$RUN/speakerd.log"
./stop.sh quiet
exit 1
