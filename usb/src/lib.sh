# Shared by the USB stick and the installed version. Read by "." and never run by itself.
PATH=/bin:/sbin:/system/bin:/vendor/bin:/system/vendor/bin:$PATH
# as in the stock /system/etc/profile, which only login shells read
LD_LIBRARY_PATH=/lib:/system/lib:/vendor/lib:/ext/lib:/system/lib/mva/
export LD_LIBRARY_PATH
export PATH
SD=/system/etc/init.d
HOOK=$SD/S95stereo
STATES="a2dp_state amp_state p2p_state"

say() { echo "$(cut -d' ' -f1 /proc/uptime 2>/dev/null)s $*"; }

# Is this the speaker and the firmware this was written for? Prints the reason if not.
supported() {
  [ "$(uname -r)" = 4.9.27-rt18 ] || { echo "kernel is $(uname -r)"; return 1; }
  case "$(uname -v)" in
    *"Oct 20 18:35:42 CST 2023"*) ;;
    *) echo "firmware build is $(uname -v)"; return 1 ;;
  esac
  grep -q '^speakermodel *= *Sharp' /system/usr/app/source_mngr/resource/source_mngr_config.ini 2>/dev/null ||
    { echo "this is not a Sharp speaker"; return 1; }
  grep -q 'speakertype *= *Bass' /system/etc/ws_spk_cfg.ini 2>/dev/null &&
    { echo "this is the subwoofer model"; return 1; }
  grep -q ad82584f /sys/bus/i2c/devices/2-0030/name 2>/dev/null || { echo "different amplifier"; return 1; }
  [ "$(wc -c < /system/vendor/bin/a2dp_player.bin 2>/dev/null)" = 172740 ] ||
    { echo "different Bluetooth player"; return 1; }
  return 0
}

speaker_id() { # last six digits of the Wi-Fi address
  sed -e 's/://g' -e 's/^......//' /sys/class/net/wlan0/address 2>/dev/null
}

wait_player() { # the sound parts of start.sh need the stock programs to be up
  i=0
  while [ $i -lt 60 ]; do
    pidof a2dp_player.bin >/dev/null && { sleep 2; return 0; }
    sleep 1; i=$((i + 1))
  done
  say "the stock Bluetooth player is not running"
}

# The stock software keeps three small state files in flash. Put copies in memory over them.
ram_states() {
  mkdir -p /tmp/stereo-states
  for s in $STATES; do
    grep -q " $SD/$s " /proc/mounts && continue
    [ -f $SD/$s ] || continue
    cat $SD/$s > /tmp/stereo-states/$s && mount -o bind /tmp/stereo-states/$s $SD/$s
  done
}

# Light and sound. Telling the stock software that Bluetooth is connected turns the light blue and
# the amplifier on; IDLE turns it red and mutes. Left alone while a phone is really connected.
# SOUNDS is the folder with ok.wav and fail.wav.
signal() { # ok | fail
  ram_states
  grep -q CONNECTED $SD/a2dp_state 2>/dev/null && { say "a phone is connected, no $1 signal"; return; }
  echo CONNECTED > $SD/a2dp_state
  i=0
  while [ $i -lt 5 ] && ! grep -q UNMUTE $SD/amp_state; do sleep 1; i=$((i + 1)); done
  V=$(amixer cget name='I2S0 Master Volume' 2>/dev/null | sed -n 's/^ *: values=//p')
  amixer cset name='I2S0 Master Volume' 165 >/dev/null 2>&1
  aplay -q -Dmtkhw "$SOUNDS/$1.wav" >/dev/null 2>&1 &
  A=$!
  i=0
  while [ $i -lt 6 ] && kill -0 $A 2>/dev/null; do sleep 1; i=$((i + 1)); done
  kill $A 2>/dev/null
  [ -n "$V" ] && amixer cset name='I2S0 Master Volume' "$V" >/dev/null 2>&1
  echo IDLE > $SD/a2dp_state
  [ "$1" = fail ] && [ -z "$LIGHT" ] || { sleep 1; return; } # LIGHT: backup.sh shows its own
  # the stereo software's own error light, if it has learned how to drive the LED
  if [ -n "$APP" ] && [ -x "$APP/speakerd" ]; then
    "$APP/speakerd" led error >/dev/null 2>&1 & # blinks until stopped, or ends at once if it can't
    A=$!
    sleep 2
    if kill -0 $A 2>/dev/null; then
      sleep 30
      kill $A 2>/dev/null
      # a change of state makes the stock software set its own light again
      echo CONNECTED > $SD/a2dp_state; sleep 2; echo IDLE > $SD/a2dp_state
      return
    fi
  fi
  for i in 1 2 3 4 5; do
    sleep 2; echo CONNECTED > $SD/a2dp_state; sleep 2; echo IDLE > $SD/a2dp_state
  done
}

# Start the stereo software. $1 its folder, $2 settings folder. For the first start only:
# $3 role, $4 password and $5 name of the speakers' own Wi-Fi network
run_app() {
  APP=$1 CONFIG_DIR=$2 ROLE_DEFAULT=$3 AP_PASSWORD_DEFAULT=$4 AP_NAME_DEFAULT=$5
  export CONFIG_DIR ROLE_DEFAULT AP_PASSWORD_DEFAULT AP_NAME_DEFAULT
  mkdir -p "$CONFIG_DIR"
  ram_states
  # stock telnet lets anyone on the network in as root without a password
  if [ -e "$CONFIG_DIR/keep-telnet" ]; then export KEEP_TELNET=1; else killall telnetd 2>/dev/null; fi
  if ! grep -q CONFIG_DIR "$APP/start.sh"; then
    # the first stereo version keeps its settings next to the programs
    [ -f "$CONFIG_DIR/stereo.conf" ] ||
      sed -e "s/^ROLE=.*/ROLE=$ROLE_DEFAULT/" -e "s/^DIRECT_PASSWORD=.*/DIRECT_PASSWORD=$4/" \
        "$APP/stereo.conf" > "$CONFIG_DIR/stereo.conf"
    cp "$CONFIG_DIR/stereo.conf" "$APP/stereo.conf"
  fi
  rm -f /tmp/.stereo-start-rc
  ( cd "$APP" && ./start.sh </dev/null >/tmp/stereo-start.log 2>&1; echo $? > /tmp/.stereo-start-rc ) &
  i=0
  while [ $i -lt 120 ] && [ ! -s /tmp/.stereo-start-rc ]; do sleep 1; i=$((i + 1)); done
  RC=$(cat /tmp/.stereo-start-rc 2>/dev/null)
  say "start.sh: result ${RC:-none after 120 s}"
  [ "$RC" = 0 ]
}

stop_app() { [ -x "$1/stop.sh" ] && "$1/stop.sh" >/dev/null 2>&1 </dev/null; return 0; }
