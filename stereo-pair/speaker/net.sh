#!/bin/sh
# Network work for speakerd, one job per call. The last line is "RESULT ok ADDRESS" or "RESULT REASON".
#   net.sh station   join NET_SSID (hex) with NET_KEY (64 hex digits, or "open"), for WAIT seconds
#   net.sh ap        run this speaker's own network, AP_NAME with AP_KEY
#   net.sh scan      list networks in $RUN/scan.txt
#   net.sh phones    count the devices on this speaker's own network
#   net.sh down      leave everything
# Nothing is written to flash, and wpa_supplicant's own file is never saved.
RUN=${RUN:-/tmp/stereo-run}
CTRL=$RUN/hostapd
WPA="wpa_cli -i wlan0"
IP=192.168.77.1
umask 077

result() { echo "RESULT $1"; exit 0; }
address() { ifconfig "$1" 2>/dev/null | grep 'inet addr:' | sed 's/.*inet addr:\([0-9.]*\).*/\1/'; }

# The stock connect script runs udhcpc and then ntpd one after the other. Without a router either
# can wait forever, and then the script misses the next connection.
unblock() { killall ntpd 2>/dev/null; killall udhcpc 2>/dev/null; }

# Other programs on the speaker use the same Wi-Fi. If one of them ended wpa_supplicant, start it
# again the way the system did.
radio() {
  P=$(pidof wpa_supplicant)
  if $WPA ping 2>/dev/null | grep -q PONG; then
    [ -s "$RUN/supplicant.cmd" ] || cat "/proc/${P%% *}/cmdline" > "$RUN/supplicant.cmd"
    return
  fi
  [ -s "$RUN/supplicant.cmd" ] || return
  echo "wpa_supplicant does not answer, starting it again" >&2
  [ -n "$P" ] && { kill -9 $P; sleep 1; }
  setsid ./speakerd rerun "$RUN/supplicant.cmd" >/dev/null 2>&1 </dev/null &
  sleep 3
}

leave() {
  for p in "$RUN/dnsmasq.pid" "$RUN/hostapd.pid"; do
    [ -f "$p" ] && kill "$(cat "$p")" 2>/dev/null
    rm -f "$p"
  done
  route del -net 224.0.0.0 netmask 240.0.0.0 dev ap0 2>/dev/null
  route del -net 224.0.0.0 netmask 240.0.0.0 dev wlan0 2>/dev/null
  ifconfig ap0 0.0.0.0 down 2>/dev/null
  rm -f "$RUN/ap.conf"
  if [ -f "$RUN/net_id" ]; then
    $WPA remove_network "$(cat "$RUN/net_id")" >/dev/null
    rm -f "$RUN/net_id"
  fi
  $WPA disconnect >/dev/null
  unblock
  sleep 1
  ifconfig wlan0 0.0.0.0 2>/dev/null
}

look() { # refresh the list of networks; keeps the old list if nothing is heard
  if [ -n "$GENTLE" ]; then
    # A full search leaves our channel for three seconds, which is audible. With music playing, visit
    # one channel at a time and come back in between.
    for f in 2412 2437 2462 5180 5200 5220 5240 2417 2422 2427 2432 2442 2447 2452 2457 2467 2472 5260 5280 5300 5320 \
      5500 5520 5540 5560 5580 5600 5620 5640 5660 5680 5700 5745 5765 5785 5805 5825; do
      $WPA scan freq=$f >/dev/null
      usleep "${GENTLE_PAUSE:-600000}"
    done
  else
    $WPA scan >/dev/null
    sleep "${SCAN_WAIT:-5}"
  fi
  $WPA scan_results > "$RUN/scan.new"
  if [ "$(wc -l < "$RUN/scan.new")" -gt 1 ]; then mv "$RUN/scan.new" "$RUN/scan.txt"; else rm -f "$RUN/scan.new"; return 1; fi
}

station() {
  radio
  leave
  N=$($WPA add_network | grep '^[0-9]*$' | tail -n 1)
  [ -n "$N" ] || result no-wifi
  echo "$N" > "$RUN/net_id"
  $WPA set_network "$N" ssid "$NET_SSID" >/dev/null
  $WPA set_network "$N" scan_ssid 1 >/dev/null
  if [ "$NET_KEY" = open ]; then $WPA set_network "$N" key_mgmt NONE >/dev/null
  else $WPA set_network "$N" psk "$NET_KEY" | grep -q OK || { leave; result bad-key; }; fi
  $WPA bss_flush 0 >/dev/null # don't be fooled by networks heard before
  $WPA select_network "$N" >/dev/null
  $WPA enable_network "$N" >/dev/null
  $WPA reconnect >/dev/null
  i=0; shook=0; refused=0; joined=0; tried=0; hs=0
  while [ $i -lt "${WAIT:-45}" ]; do
    sleep 1; i=$((i + 1))
    case "$($WPA status | grep '^wpa_state=')" in
      *COMPLETED)
        tried=1; joined=$((joined + 1)); refused=0
        A=$(address wlan0)
        if [ -n "$A" ]; then
          iwconfig wlan0 power off 2>/dev/null
          route add -net 224.0.0.0 netmask 240.0.0.0 dev wlan0 2>/dev/null
          result "ok $A"
        fi ;;
      *4WAY_HANDSHAKE) shook=1; tried=1 ;;
      *SCANNING|*DISCONNECTED|*INACTIVE) ;;
      *) tried=1 ;;
    esac
    if $WPA list_networks | grep "^$N[^0-9]" | grep -q TEMP-DISABLED; then refused=$((refused + 1)); tried=1; fi
    # after three scans without a sign of the network it isn't there
    [ $tried = 0 ] && [ $i -ge "${SEEN_WAIT:-17}" ] && break
    # the right password is through in a second. Ten leave room for a second try, in case the router was busy
    [ $shook = 1 ] && [ $joined = 0 ] && hs=$((hs + 1))
    [ -n "$QUICK" ] && [ $joined = 0 ] && [ $hs -ge "${KEY_WAIT:-10}" ] && break
  done
  $WPA scan_results > "$RUN/scan.new"
  [ "$(wc -l < "$RUN/scan.new")" -gt 1 ] && mv "$RUN/scan.new" "$RUN/scan.txt"
  leave
  [ $joined -gt 0 ] && result no-address
  [ $shook = 1 ] && result wrong-password
  [ $refused -gt 0 ] && result refused
  result not-found
}

ap_ready() {
  S=$(hostapd_cli -p "$CTRL" -i ap0 status 2>/dev/null)
  case "$S" in
    *state=ENABLED*) return 0 ;;
    *state=*) return 1 ;;
  esac
  iwconfig ap0 2>/dev/null | grep -q Mode:Master
}

try_ap() { # band channel extra-line
  { echo "interface=ap0"; echo "driver=nl80211"; echo "ctrl_interface=$CTRL"
    echo "ssid=$AP_NAME"; echo "hw_mode=$1"; echo "channel=$2"; [ -n "$3" ] && echo "$3"
    echo "wmm_enabled=1"; echo "auth_algs=1"; echo "wpa=2"
    echo "wpa_key_mgmt=WPA-PSK"; echo "rsn_pairwise=CCMP"; echo "wpa_psk=$AP_KEY"; } > "$RUN/ap.conf"
  hostapd "$RUN/ap.conf" > "$RUN/hostapd.log" 2>&1 &
  HP=$!
  echo $HP > "$RUN/hostapd.pid"
  i=0
  while [ $i -lt 8 ]; do
    sleep 1
    kill -0 $HP 2>/dev/null || break
    if ap_ready; then echo "own network is up on channel $2 ${3:+($3)}" >&2; return 0; fi
    i=$((i + 1))
  done
  echo "channel $2 ${3:+($3) }did not start:" >&2
  kill $HP 2>/dev/null
  rm -f "$RUN/hostapd.pid"
  sleep 1
  tail -n 4 "$RUN/hostapd.log" >&2
  return 1
}

ap() {
  radio
  leave
  # once the speaker runs its own network it may not hear others, so listen first
  [ -s "$RUN/scan.txt" ] || look
  $WPA disconnect >/dev/null
  ifconfig ap0 up || result no-ap
  try_ap a 36 || try_ap a 36 country_code=PL || try_ap a 44 || try_ap g 11 || { leave; result no-channel; }
  ifconfig ap0 $IP netmask 255.255.255.0 up
  iwconfig ap0 power off 2>/dev/null
  # announcements are multicast, which needs a route now that there is no router
  route add -net 224.0.0.0 netmask 240.0.0.0 dev ap0 || echo "no multicast route: AirPlay will not show up" >&2
  # hands out addresses; no router or DNS is offered, so phones keep using mobile data
  dnsmasq --conf-file=/dev/null --user=root --group=root --port=0 --interface=ap0 --bind-interfaces \
    --dhcp-range=192.168.77.10,192.168.77.50,12h --dhcp-option=3 --dhcp-option=6 --dhcp-authoritative \
    --dhcp-leasefile="$RUN/leases" --pid-file="$RUN/dnsmasq.pid" >&2 || { leave; result no-dhcp; }
  result "ok $IP"
}

mkdir -p "$RUN"
case "$1" in
  station) station ;;
  ap) ap ;;
  scan) radio; look && result ok; result nothing-heard ;;
  phones) result "ok $(hostapd_cli -p "$CTRL" -i ap0 all_sta 2>/dev/null | grep -c '^[0-9a-fA-F][0-9a-fA-F]:[0-9a-fA-F:]*$')" ;;
  down) leave; result ok ;;
  *) echo "usage: net.sh station|ap|scan|phones|down"; exit 2 ;;
esac
